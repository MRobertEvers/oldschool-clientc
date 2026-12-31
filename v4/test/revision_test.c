/* What the manifests of this repository make of a Revision: `make -C v4 test-revision`. */
#include "game/game_config.h"
#include "game/game_host.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/rev/gameproto_revisions.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include <sys/wait.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static uint64_t
now_us(void* user)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static void
no_reads(
    void* user,
    struct ToriRS_IODoor* door)
{
    CHECK(!"a Revision reads through the door");
}

static struct GameHost const k_host = { .service_io = no_reads, .now_us = now_us };

static struct Revision*
started(char const* manifest)
{
    struct GameConfig const config = { .manifest_path = manifest };
    struct GameCoreScheduler* const s =
        GameCoreScheduler_New(GameHost_ForScheduler(&k_host), false);
    struct Strand* const strand = Strand_New(s, "startup", STRAND_NO_GUARANTEE);
    struct Revision* const r = Revision_New(GameConfig_RevisionSource(&config));
    uint64_t longest = 0;
    uint64_t sum = 0;
    int percent = 0;
    int moves = 0;

    Strand_Post(strand, CreateTask_RevisionStartup(r));
    while( Strand_Count(strand) > 0 )
    {
        uint64_t const began = now_us(NULL);
        uint64_t took;

        /* No time at all: a piece a frame. */
        GameCoreScheduler_BeginFrame(s);
        GameCoreScheduler_RunSlice(s, 0, true);
        took = now_us(NULL) - began;
        sum += took;
        longest = took > longest ? took : longest;
        CHECK(r->percent >= percent);
        moves += r->percent > percent;
        percent = r->percent;
    }
    CHECK(percent == 100);
    CHECK(moves >= 5);
    printf(
        "revision: %s in %.1f ms, the longest piece %.1f ms\n",
        manifest,
        (double)sum / 1000,
        (double)longest / 1000);
    GameCoreScheduler_Clear(s);
    Strand_Free(strand);
    GameCoreScheduler_Free(s);
    return r;
}

static void
test_243(void)
{
    struct Revision* const r = started("manifests/manifest_osrs243_replay.ini");

    CHECK(r->cache.epoch == RSCACHE_EPOCH_DAT2);
    CHECK(r->cache.revision == 243);
    CHECK(r->cache.rev);
    CHECK(r->protocol);
    CHECK(strcmp(r->protocol->name, "osrs243") == 0);
    CHECK(strcmp(r->features.name, "osrs") == 0);
    CHECK(r->features.painter_draw_distance >= TORIRS_PAINTER_DRAW_DISTANCE_MIN);
    CHECK(r->profile.camera.zoom_closest < r->profile.camera.zoom_furthest);
    CHECK(r->profile.memory.cache_locs > 0);
    CHECK(!r->lowmem.on);
    CHECK(r->lowmem.texture_size_max == 128);
    CHECK(RevConfigRefs_Get(&r->refs, "seq", "human_readyanim") == 808);
    CHECK(RevConfigRefs_Get(&r->refs, "seq", "no such name") == -1);
    CHECK(RevConfigRefs_FontCacheId(&r->refs, "b12", 0) == 496);
    CHECK(UITree_RoleFind(&r->roles, "report_button") != 0);
    CHECK(UITree_RoleFind(&r->roles, "no such name") == 0);
    CHECK(strcmp(RS_LoginReplies_String(&r->words, "loading_config"), "Loading config") == 0);
    CHECK(RS_LoginReplies_Get(&r->words, 3));
    CHECK(r->preload.count > 5);
    Revision_Free(r);
}

/* An old cache. */
static void
test_289(void)
{
    struct Revision* const r = started("manifests/manifest_rs289lc.ini");

    CHECK(r->cache.epoch == RSCACHE_EPOCH_DAT1);
    CHECK(r->cache.revision == 289);
    CHECK(strcmp(r->features.name, "lostcity") == 0);
    CHECK(ToriRS_Features_PainterDrawDistance(&r->features) == 25);
    CHECK(!r->lowmem.on);
    CHECK(RevConfigRefs_FontCacheId(&r->refs, "b12", 1) == 2);
    CHECK(r->preload.count > 5);
    Revision_Free(r);
}

/* The 64 MB client: the same revision, whose manifest says low memory. */
static void
test_289_low_memory(void)
{
    struct Revision* const r = started("manifests/manifest_rs289lc_64mb.ini");

    CHECK(r->lowmem.on);
    CHECK(r->lowmem.texture_size_max == 64);
    CHECK(r->lowmem.build_current_level);
    CHECK(r->lowmem.no_music);
    CHECK(r->lowmem.ground_decor_filter);
    CHECK(
        r->lowmem.ground_decor_keep ==
        (TORIRS_LOWMEM_DECOR_KEEP_ACTIVE | TORIRS_LOWMEM_DECOR_KEEP_FORCEDECOR));
    CHECK(r->lowmem.full_build_square_count == 3);
    Revision_Free(r);
}

/* ---- a cache that packs were built into ---- */

static void
write_text(
    char const* dir,
    char const* name,
    char const* text)
{
    char path[512];
    FILE* file;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    file = fopen(path, "w");
    CHECK(file);
    CHECK(fputs(text, file) >= 0);
    fclose(file);
}

/* `path` with the line that begins with `key` made another one. */
static char*
with_line(
    char const* path,
    char const* key,
    char const* line)
{
    enum
    {
        MOST = 1 << 20
    };
    FILE* const file = fopen(path, "r");
    char* const text = calloc(1, MOST);
    char row[4096];
    int changed = 0;

    CHECK(file && text);
    while( fgets(row, sizeof(row), file) )
    {
        bool const is = strncmp(row, key, strlen(key)) == 0;

        CHECK(strlen(text) + strlen(row) + strlen(line) < MOST);
        strcat(text, is ? line : row);
        changed += is;
    }
    fclose(file);
    CHECK(changed == 1);
    return text;
}

/* A world whose RevConfig says `wide`, and a cache whose stamp says `stamped`. */
static void
make_world(
    char const* dir,
    char const* wide,
    char const* stamped)
{
    char root[512];
    char line[1024];
    char* text;

    CHECK(getcwd(root, sizeof(root)));
    snprintf(line, sizeof(line), "wide_ids=%s\n", wide);
    text = with_line("revconfig/osrs243/client_revconfig_osrs243.ini", "wide_ids=", line);
    write_text(dir, "client_revconfig_test.ini", text);
    free(text);
    snprintf(
        line,
        sizeof(line),
        "[cache:boot]\nepoch=dat2\ngame=oldschool\nrevision=243\nquirks=none\ndir=.\n"
        "[net:boot]\nrev=osrs243\n[ui:boot]\nlogic=cs2\nclient_revconfig=client_revconfig_test."
        "ini\n"
        "client_revconfig_ui=%s/revconfig/osrs243/client_revconfig_osrs243_ui.ini\n",
        root);
    write_text(dir, "manifest.ini", line);
    snprintf(
        line,
        sizeof(line),
        "name = pack_revconfig_osrs243\nlayout_hash = 369dc5757150d8b7\nmaster_crc = cbf11161\ntag "
        "= ");
    for( char const* c = stamped; *c; c++ )
        snprintf(line + strlen(line), sizeof(line) - strlen(line), "%02x", (unsigned)*c);
    strcat(line, "\n");
    write_text(dir, "pack.stamp", line);
}

/* The client that refuses its world ends itself. */
static bool
is_refused(char const* manifest)
{
    pid_t const child = fork();
    int status;

    CHECK(child >= 0);
    if( child == 0 )
    {
        (void)started(manifest);
        _exit(0);
    }
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status));
    return WEXITSTATUS(status) != 0;
}

static void
test_packs(void)
{
    static char const* const files[] = { "client_revconfig_test.ini",
                                         "manifest.ini",
                                         "pack.stamp" };
    char dir[256];
    char manifest[512];
    struct Revision* r;

    snprintf(dir, sizeof(dir), "%s/v4_revision_XXXXXX", getenv("TMPDIR"));
    CHECK(mkdtemp(dir));
    snprintf(manifest, sizeof(manifest), "%s/manifest.ini", dir);

    make_world(dir, "none", "wide=");
    r = started(manifest);
    CHECK(strcmp(r->pack, "pack_revconfig_osrs243") == 0);
    CHECK(strcmp(r->protocol->name, "osrs243") == 0);
    Revision_Free(r);

    make_world(dir, "all", "wide=loc npc obj seq varp varbit");
    r = started(manifest);
    CHECK(strcmp(r->protocol->name, "osrs243_loc_npc_obj_seq_varp_varbit") == 0);
    CHECK(strcmp(r->cache.rev->name, r->protocol->name) == 0);
    CHECK(r->cache.revision == 243);
    Revision_Free(r);

    make_world(dir, "none", "wide=loc npc obj seq varp varbit");
    CHECK(is_refused(manifest));
    make_world(dir, "all", "wide=");
    CHECK(is_refused(manifest));

    for( size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++ )
    {
        snprintf(manifest, sizeof(manifest), "%s/%s", dir, files[i]);
        CHECK(unlink(manifest) == 0);
    }
    CHECK(rmdir(dir) == 0);
}

int
main(void)
{
    intptr_t before;

    ToriMem_Init();
    ToriMem_InstallAll();
    before = ToriMem_LiveTotal();
    test_243();
    test_289();
    test_289_low_memory();
    test_packs();
    /* The scheduler's Task is freed in the middle of it. */
    {
        struct GameConfig const config = { .manifest_path =
                                               "manifests/manifest_osrs243_replay.ini" };
        struct GameCoreScheduler* const s =
            GameCoreScheduler_New(GameHost_ForScheduler(&k_host), false);
        struct Revision* const r = Revision_New(GameConfig_RevisionSource(&config));

        GameCoreScheduler_Start(s, CreateTask_RevisionStartup(r));
        for( int i = 0; i < 4; i++ )
        {
            GameCoreScheduler_BeginFrame(s);
            GameCoreScheduler_RunSlice(s, 0, true);
        }
        CHECK(r->percent > 0);
        CHECK(r->percent < 100);
        GameCoreScheduler_Free(s);
        Revision_Free(r);
    }
    if( ToriMem_LiveTotal() != before )
    {
        ToriMem_DumpTree(stdout);
        printf("FAIL %ld bytes are left\n", (long)(ToriMem_LiveTotal() - before));
        return 1;
    }
    printf("revision: PASS\n");
    return 0;
}

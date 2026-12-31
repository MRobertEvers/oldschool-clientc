/* What the manifests of this repository make of a Revision: `make -C v4 test-revision_alone`. It is
 * linked with revision/ alone and what that needs of v3. The protocol is a name here: its table is
 * GameCore's (protocol_table_test.c). */
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "revision/revision.h"
#include <sys/wait.h>

#include <stdbool.h>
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
now_us(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* `name`: of the manifest. */
static struct Revision*
load(char const* name)
{
    uint64_t const began = now_us();
    struct Revision* const r = Revision_Load((struct RevisionSource){ .manifest_path = name });

    printf("revision: %s in %.1f ms\n", name, (double)(now_us() - began) / 1000);
    return r;
}

static bool
ends_with(
    char const* text,
    char const* end)
{
    size_t const length = strlen(text);

    return length >= strlen(end) && strcmp(text + length - strlen(end), end) == 0;
}

static void
test_243(void)
{
    struct Revision* const r = load("manifests/manifest_osrs243_replay.ini");

    CHECK(r->cache.epoch == RSCACHE_EPOCH_DAT2);
    CHECK(r->cache.revision == 243);
    CHECK(r->cache.rev);
    CHECK(strcmp(r->protocol, "osrs243") == 0);
    CHECK(strcmp(r->features.name, "osrs") == 0);
    CHECK(r->features.painter_draw_distance >= TORIRS_PAINTER_DRAW_DISTANCE_MIN);
    CHECK(r->profile.camera.zoom_closest < r->profile.camera.zoom_furthest);
    CHECK(r->profile.memory.cache_locs > 0);
    CHECK(!r->low_memory);
    CHECK(r->lowmem.texture_size_max == 128);
    CHECK(!r->lowmem.ground_untextured);
    CHECK(r->profile.memory.world_ahead_mb > 0);
    CHECK(RevConfigRefs_Get(&r->refs, "seq", "human_readyanim") == 808);
    CHECK(RevConfigRefs_Get(&r->refs, "seq", "no such name") == -1);
    CHECK(RevConfigRefs_FontCacheId(&r->refs, "b12", 0) == 496);
    CHECK(UITree_RoleFind(&r->component_roles, "report_button") != 0);
    CHECK(UITree_RoleFind(&r->component_roles, "no such name") == 0);
    CHECK(strcmp(RS_LoginReplies_String(&r->texts, "loading_config"), "Loading config") == 0);
    CHECK(RS_LoginReplies_Get(&r->texts, 3));
    CHECK(r->preload.count > 5);
    CHECK(r->title.sprite_count > 5);
    CHECK(r->title.font_count > 0);
    CHECK(ends_with(r->manifest.cache_dir, "/cache.osrs243"));
    Revision_Free(r);
}

/* A recording's protocol and cache go before the manifest's. */
static void
test_recorded(void)
{
    struct RevisionSource from = { .manifest_path = "manifests/manifest_osrs243_replay.ini",
                                   .recorded_protocol = "osrsm241",
                                   .recorded_revision = 241 };
    struct Revision* r = Revision_Load(from);

    CHECK(strcmp(r->protocol, "osrsm241") == 0);
    CHECK(r->cache.revision == 241);
    CHECK(r->manifest.cache_revision == 241);
    CHECK(ends_with(r->manifest.cache_dir, "/cache.osrs241"));
    Revision_Free(r);

    from.recorded_protocol = "osrs243";
    from.recorded_revision = 243;
    r = Revision_Load(from);
    CHECK(r->cache.revision == 243);
    CHECK(ends_with(r->manifest.cache_dir, "/cache.osrs243"));
    Revision_Free(r);
}

/* An old cache. */
static void
test_289(void)
{
    struct Revision* const r = load("manifests/manifest_rs289lc.ini");

    CHECK(r->cache.epoch == RSCACHE_EPOCH_DAT1);
    CHECK(r->cache.revision == 289);
    CHECK(strcmp(r->features.name, "lostcity") == 0);
    CHECK(ToriRS_Features_PainterDrawDistance(&r->features) == 25);
    CHECK(!r->low_memory);
    CHECK(!r->lowmem.no_sound);
    CHECK(RevConfigRefs_FontCacheId(&r->refs, "b12", 1) == 2);
    CHECK(r->preload.count > 5);
    Revision_Free(r);
}

/* Each of the clients that this one can be. */
static void
test_every_manifest(void)
{
    static struct
    {
        char const* manifest;
        char const* protocol;
        int revision;
        bool is_old; /* a cache of 2004, and the frame round the game that it has not */
    } const k_manifests[] = {
        { "manifests/manifest_osrs242_replay.ini", "osrs242", 242, false },
        { "manifests/manifest_osrs243_replay.ini", "osrs243", 243, false },
        { "manifests/manifest_osrs1.ini",          "osrs1",   1,   false },
        { "manifests/manifest_rs225lc.ini",        "rs225",   225, true  },
        { "manifests/manifest_rs245_2lc.ini",      "lc245_2", 245, true  },
        { "manifests/manifest_rs254lc.ini",        "lc254",   254, true  },
        { "manifests/manifest_rs289lc.ini",        "lc289",   289, true  },
    };

    for( int i = 0; i < (int)(sizeof(k_manifests) / sizeof(k_manifests[0])); i++ )
    {
        struct Revision* const r = load(k_manifests[i].manifest);

        CHECK(strcmp(r->protocol, k_manifests[i].protocol) == 0);
        CHECK(r->cache.revision == k_manifests[i].revision);
        CHECK((r->cache.epoch == RSCACHE_EPOCH_DAT1) == k_manifests[i].is_old);
        CHECK((r->gameframe.op_count > 0) == k_manifests[i].is_old);
        CHECK(r->title.op_count > 0);
        Revision_Free(r);
    }
}

/* The player's switch. Of an Old School world: one map, the ground plain, the sound mono. */
static void
test_243_low_memory(void)
{
    struct Revision* r;

    setenv("TORIRS_LOW_MEMORY", "1", 1);
    r = load("manifests/manifest_osrs243_replay.ini");
    unsetenv("TORIRS_LOW_MEMORY");
    CHECK(r->low_memory);
    CHECK(r->profile.memory.world_ahead_mb == 0);
    CHECK(r->lowmem.texture_size_max == 128);
    CHECK(r->lowmem.ground_untextured && !r->lowmem.ground_colour_from_table);
    CHECK(!r->lowmem.build_current_level);
    CHECK(!r->lowmem.no_sound && !r->lowmem.no_music && r->lowmem.mono);
    Revision_Free(r);
}

/* The 64 MB client: the same revision as 289, whose manifest asks for low memory mode. */
static void
test_289_low_memory(void)
{
    struct Revision* const r = load("manifests/manifest_rs289lc_64mb.ini");

    unsetenv("TORIRS_LOW_MEMORY"); /* it set that */
    CHECK(r->low_memory);
    CHECK(r->profile.memory.world_ahead_mb == 0);
    CHECK(!RevConfigProfile_KeepsTextureArchive(&r->profile));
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

/* The client that refuses its world ends itself, before there is a game. */
static bool
is_refused(char const* manifest)
{
    pid_t const child = fork();
    int status;

    CHECK(child >= 0);
    if( child == 0 )
    {
        (void)load(manifest);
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
    r = load(manifest);
    CHECK(strcmp(r->pack, "pack_revconfig_osrs243") == 0);
    CHECK(strcmp(r->protocol, "osrs243") == 0);
    Revision_Free(r);

    make_world(dir, "all", "wide=loc npc obj seq varp varbit");
    r = load(manifest);
    CHECK(strcmp(r->protocol, "osrs243_loc_npc_obj_seq_varp_varbit") == 0);
    CHECK(strcmp(r->cache.rev->name, r->protocol) == 0);
    CHECK(r->cache.revision == 243);
    Revision_Free(r);

    make_world(dir, "none", "wide=loc npc obj seq varp varbit");
    CHECK(is_refused(manifest));
    make_world(dir, "all", "wide=");
    CHECK(is_refused(manifest));

    write_text(
        dir,
        "manifest.ini",
        "[cache:boot]\nepoch=dat2\ngame=oldschool\nrevision=9999\nquirks=none\ndir=.\n");
    CHECK(is_refused(manifest));
    CHECK(is_refused("manifests/there_is_none.ini"));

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
    test_recorded();
    test_289();
    test_every_manifest();
    test_243_low_memory();
    test_289_low_memory();
    test_packs();
    if( ToriMem_LiveTotal() != before )
    {
        ToriMem_DumpTree(stdout);
        printf("FAIL %ld bytes are left\n", (long)(ToriMem_LiveTotal() - before));
        return 1;
    }
    printf("revision_alone: PASS\n");
    return 0;
}

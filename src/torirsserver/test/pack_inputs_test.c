/*
 * The server cache's input manifest (torirs_pack_inputs.h) on a small tree the
 * test writes: written, read back and checked, with no cache on disk. Each
 * class of input the build reads -- a record source, a name table, a `.spawn`
 * file, a script blob, the pack revconfig outside the tree -- is changed,
 * removed and added in turn, and each difference must be named; a touch that
 * keeps the bytes, and a file of a lane the build did not compose, must not be.
 *
 *   make -C src PLATFORM_OBJ_BASE=<objdir> test-pack-inputs
 */
#include "../torirs_pack_inputs.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int g_failed;
static int g_checks;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        g_checks++;                                                                                \
        if( !(cond) )                                                                              \
        {                                                                                          \
            g_failed++;                                                                            \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while( 0 )

static char g_root[512];

static void
mkdirs(const char* path)
{
    char buf[1024];

    snprintf(buf, sizeof(buf), "%s", path);
    for( char* c = buf + 1; *c; c++ )
    {
        if( *c == '/' )
        {
            *c = '\0';
            mkdir(buf, 0755);
            *c = '/';
        }
    }
    mkdir(buf, 0755);
}

static void
put(
    const char* rel,
    const char* text)
{
    char path[1024];
    char dir[1024];
    char* slash;
    FILE* file;

    snprintf(path, sizeof(path), "%s/%s", g_root, rel);
    snprintf(dir, sizeof(dir), "%s", path);
    slash = strrchr(dir, '/');
    assert(slash);
    *slash = '\0';
    mkdirs(dir);
    file = fopen(path, "wb");
    assert(file);
    fputs(text, file);
    fclose(file);
}

static void
drop(const char* rel)
{
    char path[1024];

    snprintf(path, sizeof(path), "%s/%s", g_root, rel);
    CHECK(unlink(path) == 0, "unlink %s", path);
}

/* Move the mtime one second on, keeping the bytes. */
static void
touch(const char* rel)
{
    char path[1024];
    struct stat info;
    struct timeval times[2];

    snprintf(path, sizeof(path), "%s/%s", g_root, rel);
    assert(stat(path, &info) == 0);
    times[0].tv_sec = info.st_mtime + 1;
    times[0].tv_usec = 0;
    times[1] = times[0];
    assert(utimes(path, times) == 0);
}

struct Seen
{
    int count;
    char lines[64][256];
};

static void
seen_report(
    void* user,
    const char* what,
    const char* path)
{
    struct Seen* seen = user;

    if( seen->count < 64 )
        snprintf(seen->lines[seen->count], sizeof(seen->lines[0]), "%s %s", what, path);
    seen->count++;
}

static int
seen_has(
    const struct Seen* seen,
    const char* line)
{
    for( int i = 0; i < seen->count && i < 64; i++ )
    {
        if( strcmp(seen->lines[i], line) == 0 )
            return 1;
    }
    return 0;
}

static char g_content[600];
static char* g_text;
static size_t g_length;

/* Check the manifest against the tree; `*seen` gets every difference. */
static int
check(struct Seen* seen)
{
    char why[256] = "";
    int result;

    memset(seen, 0, sizeof(*seen));
    result = TorirsPackInputs_Check(g_text, g_length, g_content, seen_report, seen, why,
                                    sizeof(why));
    for( int i = 0; i < seen->count && i < 64; i++ )
        printf("    %s\n", seen->lines[i]);
    return result;
}

static void
build(void)
{
    struct TorirsPackInputs* inputs = TorirsPackInputs_New(g_content);
    const char* lanes[1] = { "lane_a" };
    char path[1024];

    free(g_text);
    TorirsPackInputs_SetLanes(inputs, lanes, 1);
    TorirsPackInputs_SetSpawns(inputs, "server/scripts");
    snprintf(path, sizeof(path), "%s/out/scripts/blobs", g_root);
    TorirsPackInputs_SetBlobs(inputs, path);
    CHECK(TorirsPackInputs_AddWalks(inputs) > 0, "the walks found files");
    /* The layout: a revconfig outside the tree, a pack file inside it (also
     * reached by the walk of pack/, so listed once), scripts.info. */
    snprintf(path, sizeof(path), "%s/layout/pack_revconfig.ini", g_root);
    CHECK(TorirsPackInputs_AddFile(inputs, path), "the revconfig hashes");
    snprintf(path, sizeof(path), "%s/tree/pack/../pack/2_configs.pack", g_root);
    CHECK(TorirsPackInputs_AddFile(inputs, path), "a pack file hashes");
    snprintf(path, sizeof(path), "%s/out/scripts/scripts.info", g_root);
    CHECK(TorirsPackInputs_AddFile(inputs, path), "scripts.info hashes");
    snprintf(path, sizeof(path), "%s/out/scripts/missing", g_root);
    CHECK(!TorirsPackInputs_AddFile(inputs, path), "a missing file is not listed");
    g_text = TorirsPackInputs_Text(inputs, &g_length);
    TorirsPackInputs_Free(inputs);
}

int
main(void)
{
    struct Seen seen;
    char expect[1024];
    char why[256];

    snprintf(g_root, sizeof(g_root), "%s/pack_inputs_test.%d",
             getenv("TMPDIR") && getenv("TMPDIR")[0] ? getenv("TMPDIR") : "/tmp", (int)getpid());
    snprintf(g_content, sizeof(g_content), "%s/tree", g_root);
    put("tree/configs/all.npc.compack", "0=hans\n");
    put("tree/configs/npc/hans.npc", "[hans]\nname=Hans\n");
    put("tree/fields/npc.ini", "[field]\n");
    put("tree/pack/2_configs.pack", "9=npc\n");
    put("tree/pack/npc.alloc", "27400=td\n");
    put("tree/server/scripts/area/m50_50.spawn", "==== NPC ====\nhans 3222 3218 0\n");
    put("tree/server/scripts/area/hans.rs2", "[opnpc1,hans]\n");
    put("tree/server/scripts/area/hans.constant", "^x = 1\n");
    put("tree/ported/lane_a/configs/a.npc", "[a]\n");
    put("tree/ported/lane_a/configs/a.spawn", "==== NPC ====\na 3222 3219 0\n");
    put("tree/ported/lane_b/configs/b.npc", "[b]\n");
    put("tree/ported/lane_b/pack/npc.alloc", "27500=b\n");
    put("layout/pack_revconfig.ini", "[pack]\nrevision = 243\n");
    /* A game server's rules beside a pack revconfig in pack/<rev>/: read by
     * the server, built into no cache. */
    put("tree/pack/osrs243/server_revconfig_osrs243.ini", "[login]\ncheck_crcs = 0\n");
    put("out/scripts/scripts.info", "8 bytes!");
    put("out/scripts/blobs/0", "body0");
    put("out/scripts/blobs/1", "body1");

    build();
    printf("manifest: %zu bytes\n%s", g_length, g_text);
    CHECK(strncmp(g_text, "torirs-server-cache-inputs 1\nlanes lane_a\nspawns server/scripts\n", 64) == 0,
          "the header, lanes and spawns lines");
    CHECK(strstr(g_text, " configs/npc/hans.npc\n") != NULL, "a record source, relative");
    CHECK(strstr(g_text, " server/scripts/area/m50_50.spawn\n") != NULL, "a .spawn file");
    CHECK(strstr(g_text, " ported/lane_a/configs/a.npc\n") != NULL, "the lane's records");
    CHECK(strstr(g_text, " ported/lane_b/pack/npc.alloc\n") != NULL, "every lane's ledger");
    CHECK(strstr(g_text, "ported/lane_b/configs") == NULL, "not another lane's records");
    CHECK(strstr(g_text, "hans.rs2") == NULL, "not a script source (sscompile's manifest)");
    snprintf(expect, sizeof(expect), " %s/layout/pack_revconfig.ini\n", g_root);
    CHECK(strstr(g_text, expect) != NULL, "the revconfig outside the tree, absolute");
    snprintf(expect, sizeof(expect), " %s/out/scripts/blobs/1\n", g_root);
    CHECK(strstr(g_text, expect) != NULL, "a blob");
    CHECK(strstr(g_text, " pack/2_configs.pack\n") != NULL &&
              strstr(strstr(g_text, " pack/2_configs.pack\n") + 1, " pack/2_configs.pack\n") == NULL,
          "a file two ways reach is listed once");

    CHECK(strstr(g_text, "server_revconfig") == NULL, "not a server revconfig (no cache is built from it)");

    printf("fresh:\n");
    CHECK(check(&seen) == 0, "a fresh tree has no differences");

    printf("the server revconfig edited:\n");
    put("tree/pack/osrs243/server_revconfig_osrs243.ini", "[login]\ncheck_crcs = 1\n");
    CHECK(check(&seen) == 0, "turning the login check on does not make the cache stale");

    printf("touched (same bytes), and a lane the build did not compose grows:\n");
    touch("tree/configs/npc/hans.npc");
    put("tree/ported/lane_b/configs/b2.npc", "[b2]\n");
    CHECK(check(&seen) == 0, "a touch and another lane's file are not differences");

    printf("one of each class edited:\n");
    put("tree/configs/npc/hans.npc", "[hans]\nname=Hans the Elder\n");
    put("tree/pack/npc.alloc", "27400=td\n27401=td2\n");
    put("tree/server/scripts/area/m50_50.spawn", "==== NPC ====\nhans 3222 3217 0\n");
    put("out/scripts/blobs/0", "body0'");
    put("layout/pack_revconfig.ini", "[pack]\nrevision = 244\n");
    put("tree/fields/npc.ini", "[field]\nname=x\n");
    CHECK(check(&seen) == 6, "six edits, %d seen", seen.count);
    CHECK(seen_has(&seen, "edited configs/npc/hans.npc"), "a record source");
    CHECK(seen_has(&seen, "edited pack/npc.alloc"), "a name table");
    CHECK(seen_has(&seen, "edited server/scripts/area/m50_50.spawn"), "a .spawn file");
    CHECK(seen_has(&seen, "edited fields/npc.ini"), "a register");
    snprintf(expect, sizeof(expect), "edited %s/out/scripts/blobs/0", g_root);
    CHECK(seen_has(&seen, expect), "a script blob");
    snprintf(expect, sizeof(expect), "edited %s/layout/pack_revconfig.ini", g_root);
    CHECK(seen_has(&seen, expect), "the revconfig");

    printf("rebuilt, then files added and removed:\n");
    build();
    CHECK(check(&seen) == 0, "a rebuilt manifest is fresh");
    put("tree/configs/npc/goblin.npc", "[goblin]\n");
    put("tree/server/scripts/area2/m51_50.spawn", "==== NPC ====\n");
    put("tree/ported/lane_a/configs/a2.obj", "[a2]\n");
    put("out/scripts/blobs/2", "body2");
    drop("tree/server/scripts/area/m50_50.spawn");
    drop("out/scripts/scripts.info");
    drop("tree/configs/all.npc.compack");
    CHECK(check(&seen) == 7, "four new and three removed, %d seen", seen.count);
    CHECK(seen_has(&seen, "new configs/npc/goblin.npc"), "a new record source");
    CHECK(seen_has(&seen, "new server/scripts/area2/m51_50.spawn"), "a new .spawn file");
    CHECK(seen_has(&seen, "new ported/lane_a/configs/a2.obj"), "a new file of a composed lane");
    snprintf(expect, sizeof(expect), "new %s/out/scripts/blobs/2", g_root);
    CHECK(seen_has(&seen, expect), "a new blob");
    CHECK(seen_has(&seen, "removed server/scripts/area/m50_50.spawn"), "a removed .spawn file");
    CHECK(seen_has(&seen, "removed configs/all.npc.compack"), "a removed name table");
    snprintf(expect, sizeof(expect), "removed %s/out/scripts/scripts.info", g_root);
    CHECK(seen_has(&seen, expect), "a removed scripts.info");

    printf("not a manifest:\n");
    why[0] = '\0';
    CHECK(TorirsPackInputs_Check("torirs-server-pack 3\n", 21, g_content, seen_report, &seen, why,
                                 sizeof(why)) == -1 &&
              why[0],
          "a foreign header is refused: %s", why);
    CHECK(TorirsPackInputs_Check("torirs-server-cache-inputs 1\ninput x\n", 37, g_content,
                                 seen_report, &seen, why, sizeof(why)) == -1,
          "a broken input line is refused: %s", why);

    free(g_text);
    {
        char command[700];

        snprintf(command, sizeof(command), "rm -rf %s", g_root);
        CHECK(system(command) == 0, "cleanup");
    }
    printf("pack_inputs_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

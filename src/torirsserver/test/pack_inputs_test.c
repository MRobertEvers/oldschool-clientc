/*
 * The server cache's input manifest (torirs_pack_inputs.h) on a small tree the
 * test writes: written, read back and checked, with no cache on disk. Each
 * class of input the build reads -- a record source its world's list names, a
 * name table, a list, a `.spawn` file the build added, a script blob, the pack
 * revconfig outside the tree -- is changed, removed and added in turn, and each
 * difference must be named; a touch that keeps the bytes must not be, and a
 * file no list names is no input (nothing walks a folder).
 *
 *   make -C src PLATFORM_OBJ_BASE=<objdir> test-pack-inputs
 */
#include "mem/torirs_mem.h"
#include "../torirs_pack_inputs.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <process.h>
#include <windows.h>
#define test_mkdir(path) _mkdir(path)
#define test_getpid() _getpid()
#else
#include <sys/time.h>
#include <unistd.h>
#define test_mkdir(path) mkdir(path, 0755)
#define test_getpid() getpid()
#endif

/* A file's mtime set to `ns` since 1970, at full resolution where the file
 * system keeps one (a FILETIME's 100 ns on Windows). */
static void
set_mtime_ns(
    const char* path,
    long long ns)
{
#ifdef _WIN32
    HANDLE h = CreateFileA(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    unsigned long long ticks = (unsigned long long)(ns / 100) + 116444736000000000ull;
    FILETIME ft;

    assert(h != INVALID_HANDLE_VALUE);
    ft.dwLowDateTime = (DWORD)ticks;
    ft.dwHighDateTime = (DWORD)(ticks >> 32);
    assert(SetFileTime(h, NULL, &ft, &ft));
    CloseHandle(h);
#else
    struct timespec times[2];

    times[0].tv_sec = (time_t)(ns / 1000000000ll);
    times[0].tv_nsec = (long)(ns % 1000000000ll);
    times[1] = times[0];
    assert(utimensat(AT_FDCWD, path, times, 0) == 0);
#endif
}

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
            test_mkdir(buf);
            *c = '/';
        }
    }
    test_mkdir(buf);
}

/* Write `text`, its mtime as the clock left it (within the racy margin of a
 * build that follows at once). */
static void
put_now(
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

/* Write `text` under an mtime an hour back, a second later than the last
 * put's: older than any build's racy margin, and moved by every put. */
static void
put(
    const char* rel,
    const char* text)
{
    static long ago = 3600;
    char path[1024];

    put_now(rel, text);
    snprintf(path, sizeof(path), "%s/%s", g_root, rel);
    set_mtime_ns(path, ((long long)time(NULL) - ago--) * 1000000000ll);
}

/* `rel`'s full-resolution mtime, and put back exactly. */
static long long
mtime_of(const char* rel)
{
    char path[1024];
    struct stat info;

    snprintf(path, sizeof(path), "%s/%s", g_root, rel);
    assert(stat(path, &info) == 0);
    return TorirsPackInputs_FileMtime(path, &info);
}

static void
mtime_set(
    const char* rel,
    long long when)
{
    char path[1024];

    snprintf(path, sizeof(path), "%s/%s", g_root, rel);
    set_mtime_ns(path, when);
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

    snprintf(path, sizeof(path), "%s/%s", g_root, rel);
    assert(stat(path, &info) == 0);
    set_mtime_ns(path, ((long long)info.st_mtime + 1) * 1000000000ll);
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

/* The fixture's world files, as its lists name them (content-root relative). */
#define HANS "scripts/areas/area_lumbridge/osrs243/hans.npc"
#define SPAWN "scripts/areas/area_lumbridge/osrs243/m50_50.spawn"

static char g_content[600];
static char g_cache[600];
static char* g_text;
static size_t g_length;
static struct TorirsPackInputsStat g_stat;

/* Check the manifest against the tree; `*seen` gets every difference. */
static int
check(struct Seen* seen)
{
    char why[256] = "";
    int result;

    memset(seen, 0, sizeof(*seen));
    TorirsPackInputsStat_Free(&g_stat);
    TorirsPackInputsStat_Load(&g_stat, g_cache);
    result = TorirsPackInputs_Check(g_text, g_length, g_content, &g_stat, seen_report, seen, why,
                                    sizeof(why));
    for( int i = 0; i < seen->count && i < 64; i++ )
        printf("    %s\n", seen->lines[i]);
    return result;
}

static void
build(void)
{
    struct TorirsPackInputs* inputs = TorirsPackInputs_New(g_content);
    char path[1024];

    ToriMem_Free(ToriMem_ServerContent(), g_text);
    /* The tree the content root sits in: the layout and the script outputs
     * beside the tree are spelled through it (`../layout/...`). */
    TorirsPackInputs_SetRoot(inputs, g_root);
    snprintf(path, sizeof(path), "%s/out/scripts/blobs", g_root);
    TorirsPackInputs_SetBlobs(inputs, path);
    CHECK(TorirsPackInputs_AddWalks(inputs) > 0, "the lists named files");
    /* The layout: a revconfig outside the tree, a pack file inside it (also
     * reached through the tree's tables, so listed once), a spawn file (as a
     * listed build adds each its spawn list names), scripts.info. */
    snprintf(path, sizeof(path), "%s/layout/pack_revconfig.ini", g_root);
    CHECK(TorirsPackInputs_AddFile(inputs, path), "the revconfig hashes");
    snprintf(path, sizeof(path), "%s/tree/pack/osrs243/../osrs243/npc.pack", g_root);
    CHECK(TorirsPackInputs_AddFile(inputs, path), "a pack file hashes");
    snprintf(path, sizeof(path), "%s/tree/" SPAWN, g_root);
    CHECK(TorirsPackInputs_AddFile(inputs, path), "a spawn file hashes");
    snprintf(path, sizeof(path), "%s/out/scripts/scripts.info", g_root);
    CHECK(TorirsPackInputs_AddFile(inputs, path), "scripts.info hashes");
    snprintf(path, sizeof(path), "%s/out/scripts/missing", g_root);
    CHECK(!TorirsPackInputs_AddFile(inputs, path), "a missing file is not listed");
    g_text = TorirsPackInputs_Text(inputs, &g_length);
    CHECK(g_text != NULL, "the manifest is written");
    {
        size_t stat_length = 0;
        char* stat_text = TorirsPackInputs_StatText(inputs, NULL, 0, &stat_length);
        char path[700];
        FILE* out;

        snprintf(path, sizeof(path), "%s/%s", g_cache, TORIRS_PACK_INPUTS_STAT_FILE);
        mkdirs(g_cache);
        out = fopen(path, "wb");
        assert(out);
        fwrite(stat_text, 1, stat_length, out);
        fclose(out);
        ToriMem_Free(ToriMem_ServerContent(), stat_text);
    }
    TorirsPackInputs_Free(inputs);
}

int
main(void)
{
    struct Seen seen;
    char expect[1024];
    char why[256];

    snprintf(g_root, sizeof(g_root), "%s/pack_inputs_test.%d",
             getenv("TMPDIR") && getenv("TMPDIR")[0] ? getenv("TMPDIR") : "/tmp", (int)test_getpid());
    snprintf(g_content, sizeof(g_content), "%s/tree", g_root);
    snprintf(g_cache, sizeof(g_cache), "%s/cache.server", g_root);
    put("tree/meta.ini", "[cache]\nrev_name = osrs243\n");
    put("tree/pack/osrs243/varp.pack", "0=mcannon\n");
    put("tree/pack/osrs243/npc.packsources", HANS "\n");
    put("tree/pack/osrs243/script.packsources",
        "scripts/areas/area_lumbridge/osrs243/hans.rs2\nscripts/areas/area_lumbridge/osrs243/hans.constant\n");
    put("tree/" HANS, "[hans]\nname=Hans\n");
    put("tree/fields/npc.ini", "[field]\n");
    put("tree/pack/osrs243/2_configs.pack", "9=npc\n");
    put("tree/pack/osrs243/npc.pack", "0=hans\n27400=td\n");
    put("tree/" SPAWN, "==== NPC ====\nhans 3222 3218 0\n");
    put("tree/scripts/areas/area_lumbridge/osrs243/hans.rs2", "[opnpc1,hans]\n");
    put("tree/scripts/areas/area_lumbridge/osrs243/hans.constant", "^x = 1\n");
    /* Beside the listed files and named by no list: not an input. */
    put("tree/scripts/areas/area_lumbridge/osrs243/stray.npc", "[stray]\n");
    put("layout/pack_revconfig.ini", "[pack]\nrevision = 243\n");
    /* A game server's rules beside a pack revconfig in pack/<rev>/: read by
     * the server, built into no cache. */
    put("tree/pack/osrs243/server_revconfig_osrs243.ini", "[login]\ncheck_crcs = 0\n");
    put("out/scripts/scripts.info", "8 bytes!");
    put("out/scripts/blobs/0", "body0");
    put("out/scripts/blobs/1", "body1");

    build();
    printf("manifest: %zu bytes\n%s", g_length, g_text);
    CHECK(strncmp(g_text, "torirs-server-cache-inputs 3\nspawns -\n", 38) == 0,
          "the header and spawns lines");
    {
        /* `input <size> <hash> <path>`: no mtime, so the bytes are the
         * content's and not the build's. */
        const char* line = strstr(g_text, "\ninput ");
        long long size = 0;
        char hash[32] = "";
        char path[256] = "";

        CHECK(line && sscanf(line + 7, "%lld %31s %255s", &size, hash, path) == 3 &&
                  strlen(hash) == 16 && path[0] != '/',
              "an input line is <size> <16-hex hash> <relative path>");
    }
    CHECK(strstr(g_text, "\nroot ..\n") != NULL, "the root line");
    CHECK(strstr(g_text, " " HANS "\n") != NULL, "a record source, relative");
    CHECK(strstr(g_text, " pack/osrs243/npc.packsources\n") != NULL, "its list");
    CHECK(strstr(g_text, " scripts/areas/area_lumbridge/osrs243/hans.constant\n") != NULL, "a constant file the script list names");
    CHECK(strstr(g_text, "script.packsources") == NULL, "not the script list (a new script is sscompile's)");
    CHECK(strstr(g_text, "stray.npc") == NULL, "not a file no list names");
    CHECK(strstr(g_text, "2_configs.pack") == NULL, "not a pack file no table or caller names");
    CHECK(strstr(g_text, " " SPAWN "\n") != NULL, "a .spawn file");
    CHECK(strstr(g_text, "hans.rs2") == NULL, "not a script source (sscompile's manifest)");
    CHECK(strstr(g_text, " ../layout/pack_revconfig.ini\n") != NULL,
          "the revconfig outside the content root, through the root");
    CHECK(strstr(g_text, " ../out/scripts/blobs/1\n") != NULL, "a blob");
    CHECK(strstr(g_text, " /") == NULL, "no absolute path");
    CHECK(strstr(g_text, " pack/osrs243/npc.pack\n") != NULL &&
              strstr(strstr(g_text, " pack/osrs243/npc.pack\n") + 1, " pack/osrs243/npc.pack\n") == NULL,
          "a file two ways reach is listed once");

    CHECK(strstr(g_text, "server_revconfig") == NULL, "not a server revconfig (no cache is built from it)");

    printf("fresh:\n");
    CHECK(check(&seen) == 0, "a fresh tree has no differences");
    CHECK(g_stat.present && g_stat.checked > 0 && g_stat.hashed == 0,
          "inputs.stat vouches for every input: %d checked, %d hashed", g_stat.checked,
          g_stat.hashed);

    printf("no inputs.stat:\n");
    {
        char path[700];

        snprintf(path, sizeof(path), "%s/%s", g_cache, TORIRS_PACK_INPUTS_STAT_FILE);
        snprintf(expect, sizeof(expect), "%s.aside", path);
        CHECK(rename(path, expect) == 0, "inputs.stat moved aside");
        CHECK(check(&seen) == 0, "without it a fresh tree is still fresh");
        CHECK(!g_stat.present && g_stat.why[0] && g_stat.hashed == g_stat.checked &&
                  g_stat.hashed > 0,
              "and every input was hashed (%d of %d): %s", g_stat.hashed, g_stat.checked,
              g_stat.why);
        CHECK(rename(expect, path) == 0, "inputs.stat back");
    }

    printf("the server revconfig edited:\n");
    put("tree/pack/osrs243/server_revconfig_osrs243.ini", "[login]\ncheck_crcs = 1\n");
    CHECK(check(&seen) == 0, "turning the login check on does not make the cache stale");

    printf("touched (same bytes):\n");
    touch("tree/" HANS);
    CHECK(check(&seen) == 0, "a touch is not a difference");
    CHECK(g_stat.present && g_stat.hashed == 1,
          "the touched file is the one inputs.stat no longer vouches for: %d hashed",
          g_stat.hashed);

    printf("one of each class edited:\n");
    put("tree/" HANS, "[hans]\nname=Hans the Elder\n");
    put("tree/pack/osrs243/npc.pack", "0=hans\n27400=td\n27401=td2\n");
    put("tree/" SPAWN, "==== NPC ====\nhans 3222 3217 0\n");
    put("out/scripts/blobs/0", "body0'");
    put("layout/pack_revconfig.ini", "[pack]\nrevision = 244\n");
    put("tree/fields/npc.ini", "[field]\nname=x\n");
    CHECK(check(&seen) == 6, "six edits, %d seen", seen.count);
    CHECK(seen_has(&seen, "edited " HANS), "a record source");
    CHECK(seen_has(&seen, "edited pack/osrs243/npc.pack"), "an id table");
    CHECK(seen_has(&seen, "edited " SPAWN), "a .spawn file");
    CHECK(seen_has(&seen, "edited fields/npc.ini"), "a register");
    CHECK(seen_has(&seen, "edited ../out/scripts/blobs/0"), "a script blob");
    CHECK(seen_has(&seen, "edited ../layout/pack_revconfig.ini"), "the revconfig");

    printf("rebuilt, then files added and removed:\n");
    build();
    CHECK(check(&seen) == 0, "a rebuilt manifest is fresh");
    put("tree/scripts/areas/area_lumbridge/osrs243/goblin.npc", "[goblin]\n");
    put("tree/pack/osrs243/npc.packsources", HANS "\nscripts/areas/area_lumbridge/osrs243/goblin.npc\n");
    put("tree/scripts/areas/area_lumbridge/osrs243/goblin2.npc", "[goblin2]\n"); /* named by no list */
    put("out/scripts/blobs/2", "body2");
    drop("tree/" SPAWN);
    drop("out/scripts/scripts.info");
    drop("tree/pack/osrs243/varp.pack");
    CHECK(check(&seen) == 6, "two new, a list edited and three removed, %d seen", seen.count);
    CHECK(seen_has(&seen, "new scripts/areas/area_lumbridge/osrs243/goblin.npc"), "a new record source its list names");
    CHECK(seen_has(&seen, "edited pack/osrs243/npc.packsources"), "the list that names it");
    CHECK(!seen_has(&seen, "new scripts/areas/area_lumbridge/osrs243/goblin2.npc"), "a file no list names is not new");
    CHECK(seen_has(&seen, "new ../out/scripts/blobs/2"), "a new blob");
    CHECK(seen_has(&seen, "removed " SPAWN), "a removed .spawn file");
    CHECK(seen_has(&seen, "removed pack/osrs243/varp.pack"), "a removed id table");
    CHECK(seen_has(&seen, "removed ../out/scripts/scripts.info"), "a removed scripts.info");

    printf("racy: other bytes of the same length under the very same mtime:\n");
    {
        long long when;

        put("out/scripts/scripts.info", "8 bytes!"); /* dropped above */
        put("tree/" SPAWN, "==== NPC ====\nhans 3222 3218 0\n"); /* and this */
        /* Written as the build begins (a save and a Submit in one second):
         * inputs.stat records it, and cannot vouch for it. */
        put_now("tree/" HANS, "[hans]\nname=Hans 7\n");
        when = mtime_of("tree/" HANS);
        build();
        CHECK(check(&seen) == 0, "a fresh manifest of a racy file is fresh");
        CHECK(g_stat.hashed >= 1, "and the racy file was hashed: %d hashed", g_stat.hashed);
        put_now("tree/" HANS, "[hans]\nname=Hans 9\n");
        mtime_set("tree/" HANS, when);
        CHECK(check(&seen) == 1 && seen_has(&seen, "edited " HANS),
              "the edit under the same size and mtime is seen, %d seen", seen.count);
        /* An older mtime with other bytes (a checkout of an older version):
         * compared for inequality, never "newer than". */
        put("tree/" HANS, "[hans]\nname=Hans 1\n");
        build();
        put("tree/" HANS, "[hans]\nname=Hans 2\n");
        mtime_set("tree/" HANS, 1000000000ll);
        CHECK(check(&seen) == 1 && seen_has(&seen, "edited " HANS),
              "an mtime moved backwards is a change, %d seen", seen.count);
        put("tree/" HANS, "[hans]\nname=Hans\n");
        build();
    }

    printf("an input outside the tree, and no root:\n");
    {
        struct TorirsPackInputs* inputs = TorirsPackInputs_New(g_content);
        size_t length = 0;
        char path[1024];

        snprintf(path, sizeof(path), "%s/layout/pack_revconfig.ini", g_root);
        CHECK(TorirsPackInputs_AddFile(inputs, path), "it hashes");
        CHECK(TorirsPackInputs_Text(inputs, &length) == NULL,
              "the manifest is refused rather than name an absolute path");
        TorirsPackInputs_Free(inputs);
    }

    printf("sscompile's manifest as the cache stores it:\n");
    {
        static const char manifest[] =
            "torirs-script-pack 1\n"
            "# Written by sscompile.\n"
            "config 833ef39852a77d89\n"
            "generation 9\n"
            "output script.dat 29012093 d525e84420913528\n"
            "script 0 795ea0b4d2f86bbd 3 0 [ai_queue1,al_kharid_warrior]\n"
            "retired 7 [proc,gone]\n"
            "input 426 1796993119444941665 f21f746028ee3d3d pack/osrs243/stat.pack\n"
            "unit 805 1796993119810621806 73ac065f3b4a0d25 4 scripts/a/osrs243/b.rs2\n";
        size_t length = 0;
        char* stored = TorirsPackInputs_ScriptManifestStored(manifest, sizeof(manifest) - 1, &length);
        struct TorirsPackInputs* inputs = TorirsPackInputs_New(g_content);
        char* stat_text;

        printf("%s", stored ? stored : "(null)\n");
        CHECK(stored && strcmp(stored,
                               TORIRS_SCRIPT_PACK_STORED_HEADER "\n"
                               "output script.dat 29012093 d525e84420913528\n"
                               "input 426 f21f746028ee3d3d pack/osrs243/stat.pack\n"
                               "unit 805 73ac065f3b4a0d25 scripts/a/osrs243/b.rs2\n") == 0,
              "config, generation, mtimes, revisions, script and retired lines are gone");
        CHECK(TorirsPackInputs_ScriptManifestStored("torirs-server-pack 1\n", 21, &length) == NULL,
              "another manifest is refused");
        stat_text = TorirsPackInputs_StatText(inputs, manifest, sizeof(manifest) - 1, &length);
        CHECK(strstr(stat_text, "stat 805 1796993119810621806 scripts/a/osrs243/b.rs2\n") &&
                  strstr(stat_text, "stat 426 1796993119444941665 pack/osrs243/stat.pack\n"),
              "its mtimes are inputs.stat's");
        ToriMem_Free(ToriMem_ServerContent(), stat_text);
        ToriMem_Free(ToriMem_ServerContent(), stored);
        TorirsPackInputs_Free(inputs);
    }

    printf("not a manifest:\n");
    why[0] = '\0';
    CHECK(TorirsPackInputs_Check("torirs-server-pack 3\n", 21, g_content, &g_stat, seen_report, &seen,
                                 why, sizeof(why)) == -1 &&
              why[0],
          "a foreign header is refused: %s", why);
    CHECK(TorirsPackInputs_Check("torirs-server-cache-inputs 3\ninput x\n", 37, g_content, &g_stat,
                                 seen_report, &seen, why, sizeof(why)) == -1,
          "a broken input line is refused: %s", why);
    {
        static const char spawns[] = "torirs-server-cache-inputs 3\nspawns scripts/areas\nblobs -\n";
        static const char walk[] = "torirs-server-cache-inputs 3\nspawns -\nblobs -\nwalk pack/osrs1\n";

        CHECK(TorirsPackInputs_Check(spawns, sizeof(spawns) - 1, g_content, &g_stat, seen_report,
                                     &seen, why, sizeof(why)) == -1,
              "an older build's spawn folder is refused (nothing walks one): %s", why);
        CHECK(TorirsPackInputs_Check(walk, sizeof(walk) - 1, g_content, &g_stat, seen_report, &seen,
                                     why, sizeof(why)) == -1,
              "an older build's walk of folders is refused: %s", why);
    }

    ToriMem_Free(ToriMem_ServerContent(), g_text);
    TorirsPackInputsStat_Free(&g_stat);
    {
        char command[700];

#ifdef _WIN32
        snprintf(command, sizeof(command), "cmd /c rd /s /q \"%s\"", g_root);
        for( char* q = command; *q; q++ )
            if( *q == '/' )
                *q = '\\';
#else
        snprintf(command, sizeof(command), "rm -rf %s", g_root);
#endif
        CHECK(system(command) == 0, "cleanup");
    }
    printf("pack_inputs_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

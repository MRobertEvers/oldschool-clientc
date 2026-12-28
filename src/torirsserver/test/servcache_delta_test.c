/*
 * A running world's view of a development store's deltas
 * (torirs_server_servcache_delta.c): the session folder of a generation's
 * half; delta(from+1)..delta(to) composed from the files the store writes --
 * a group added then removed is nothing, a record changed twice once, a
 * script changed then deleted is deleted, squares and spawn squares the union,
 * a restart sentence of any generation kept; a world one generation behind
 * gets exactly that generation's delta; a missing delta is said, not guessed.
 *
 *   servcache_delta_test <scratch folder>
 */
#include "mem/torirs_mem.h"
#include "torirsserver/torirs_server_servcache.h"

#include "devstore/devstore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#define mkdir_one(p) _mkdir(p)
#else
#define mkdir_one(p) mkdir(p, 0755)
#endif

static int g_checks;
static int g_failed;

#define CHECK(cond, ...)                                                                                              \
    do                                                                                                               \
    {                                                                                                                \
        g_checks++;                                                                                                  \
        if( !(cond) )                                                                                                \
        {                                                                                                            \
            g_failed++;                                                                                              \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                              \
            printf(__VA_ARGS__);                                                                                     \
            printf("\n");                                                                                            \
        }                                                                                                            \
        else                                                                                                         \
        {                                                                                                            \
            printf("ok   ");                                                                                         \
            printf(__VA_ARGS__);                                                                                     \
            printf("\n");                                                                                            \
        }                                                                                                            \
    } while( 0 )

static char g_session[1024];

static void
mkdirs(const char* path)
{
    char buf[2048];
    snprintf(buf, sizeof(buf), "%s", path);
    for( char* p = buf + 1; *p; p++ )
        if( *p == '/' )
        {
            *p = '\0';
            mkdir_one(buf);
            *p = '/';
        }
    mkdir_one(buf);
}

/* Publish `delta` as generation `delta->generation`'s delta file. */
static void
publish(const struct DevStore_Delta* delta)
{
    char dir[2048];
    char path[2100];
    size_t size = 0;
    char* text = DevStore_DeltaEncode(delta, &size);
    FILE* file;

    DevStore_GenDir(g_session, delta->generation, dir, sizeof(dir));
    mkdirs(dir);
    snprintf(path, sizeof(path), "%s/%s", dir, DEVSTORE_DELTA_FILE);
    file = fopen(path, "wb");
    if( !file || fwrite(text, 1, size, file) != size )
    {
        printf("FAIL cannot write %s\n", path);
        exit(1);
    }
    fclose(file);
    ToriMem_Free(ToriMem_ServerContent(), text);
}

int
main(int argc, char** argv)
{
    char out[1024];
    char why[512];
    struct DevStore_Delta d;

    if( argc != 2 )
    {
        printf("usage: servcache_delta_test <scratch folder>\n");
        return 2;
    }
    snprintf(g_session, sizeof(g_session), "%s/session", argv[1]);
    mkdirs(g_session);

    CHECK(ToriRSServer_StoreSessionOf("C:\\x\\S\\devstore\\gen\\3\\server", out, sizeof(out)) && strcmp(out, "C:/x/S") == 0,
        "a generation's half names its session (%s)", out);
    CHECK(ToriRSServer_StoreSessionOf("/a/devstore/gen/1/x/devstore/gen/12/client", out, sizeof(out))
              && strcmp(out, "/a/devstore/gen/1/x") == 0,
        "the last devstore/gen in the path is the store's (%s)", out);
    CHECK(!ToriRSServer_StoreSessionOf("/a/build/servcache/torirs/server", out, sizeof(out)),
        "a packed cache's folder is no generation");

    /* Generation 2: a client group added, a record and a script changed, a
     * square. */
    {
        struct DevStore_DeltaGroup cg[] = { { 5, 100, DEVSTORE_ADDED }, { 5, 200, DEVSTORE_CHANGED } };
        struct DevStore_DeltaGroup sg[] = { { 2, 9, DEVSTORE_CHANGED } };
        struct DevStore_DeltaRecord sr[] = { { 9, 10, DEVSTORE_CHANGED, NULL } };
        struct DevStore_DeltaScript sc[] = { { 7, DEVSTORE_CHANGED, "[proc,seven]" } };
        struct DevStore_DeltaSquare sq[] = { { 50, 50 } };
        memset(&d, 0, sizeof(d));
        d.generation = 2;
        d.parent = 1;
        d.client_groups = cg;
        d.client_group_count = 2;
        d.server_groups = sg;
        d.server_group_count = 1;
        d.server_records = sr;
        d.server_record_count = 1;
        d.scripts = sc;
        d.script_count = 1;
        d.squares = sq;
        d.square_count = 1;
        publish(&d);
    }
    /* Generation 3: that group removed again, the record changed again, a
     * record added with its name, the script deleted, a spawn square. */
    {
        struct DevStore_DeltaGroup cg[] = { { 5, 100, DEVSTORE_REMOVED } };
        struct DevStore_DeltaGroup sg[] = { { 2, 9, DEVSTORE_CHANGED } };
        struct DevStore_DeltaRecord sr[] = { { 9, 10, DEVSTORE_CHANGED, NULL }, { 9, 11, DEVSTORE_ADDED, "npc_new" } };
        struct DevStore_DeltaScript sc[] = { { 7, DEVSTORE_REMOVED, "[proc,seven]" } };
        struct DevStore_DeltaSquare sp[] = { { 50, 51 } };
        memset(&d, 0, sizeof(d));
        d.generation = 3;
        d.parent = 2;
        d.client_groups = cg;
        d.client_group_count = 1;
        d.server_groups = sg;
        d.server_group_count = 1;
        d.server_records = sr;
        d.server_record_count = 2;
        d.scripts = sc;
        d.script_count = 1;
        d.spawn_squares = sp;
        d.spawn_square_count = 1;
        publish(&d);
    }
    /* Generation 4: a restart by nature. */
    {
        struct DevStore_DeltaGroup sg[] = { { 2, 14, DEVSTORE_CHANGED } };
        char* restart[] = { "config varp quest_x (new): a varp moves player slots" };
        memset(&d, 0, sizeof(d));
        d.generation = 4;
        d.parent = 3;
        d.server_groups = sg;
        d.server_group_count = 1;
        d.restart = restart;
        d.restart_count = 1;
        publish(&d);
    }

    CHECK(ToriRSServer_StoreDeltaBetween(g_session, 2, 3, &d, why, sizeof(why)), "one generation behind: %s", why);
    CHECK(d.parent == 2 && d.generation == 3, "it spans 2..3 (%u..%u)", d.parent, d.generation);
    CHECK(d.client_group_count == 1 && d.client_groups[0].group == 100 && d.client_groups[0].change == DEVSTORE_REMOVED,
        "exactly generation 3's delta: the group removed");
    CHECK(d.server_record_count == 2 && d.server_records[1].name && strcmp(d.server_records[1].name, "npc_new") == 0,
        "an added record keeps its name");
    DevStore_DeltaFree(&d);

    CHECK(ToriRSServer_StoreDeltaBetween(g_session, 1, 3, &d, why, sizeof(why)), "two generations behind: %s", why);
    CHECK(d.parent == 1 && d.generation == 3, "it spans 1..3");
    CHECK(d.client_group_count == 1 && d.client_groups[0].index == 5 && d.client_groups[0].group == 200,
        "a group added then removed is nothing; the other stays (%d)", d.client_group_count);
    CHECK(d.server_group_count == 1 && d.server_groups[0].change == DEVSTORE_CHANGED, "a group changed twice is once");
    CHECK(d.server_record_count == 2 && d.server_records[0].id == 10 && d.server_records[0].change == DEVSTORE_CHANGED
              && d.server_records[1].id == 11 && d.server_records[1].change == DEVSTORE_ADDED,
        "records: the changed one once, the added one added");
    CHECK(d.script_count == 1 && d.scripts[0].change == DEVSTORE_REMOVED, "a script changed then deleted is deleted");
    CHECK(d.square_count == 1 && d.squares[0].x == 50 && d.squares[0].z == 50, "the square of generation 2");
    CHECK(d.spawn_square_count == 1 && d.spawn_squares[0].z == 51, "the spawn square of generation 3");
    CHECK(d.restart_count == 0, "no restart");
    DevStore_DeltaFree(&d);

    CHECK(ToriRSServer_StoreDeltaBetween(g_session, 1, 4, &d, why, sizeof(why)), "three behind: %s", why);
    CHECK(d.restart_count == 1 && strstr(d.restart[0], "varp"), "a restart of any generation between is kept");
    CHECK(d.server_group_count == 2, "and its group too (%d)", d.server_group_count);
    DevStore_DeltaFree(&d);

    why[0] = '\0';
    CHECK(!ToriRSServer_StoreDeltaBetween(g_session, 3, 6, &d, why, sizeof(why)) && why[0],
        "a generation with no delta is refused, said: %s", why);

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

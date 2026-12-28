/*
 * devstore.h's codec half: the delta, the service's request / cancel /
 * answer, the verdict and the session paths, round-tripped and refused.
 *
 *   devstore_codec_test <scratch dir>
 */
#include "mem/torirs_mem.h"
#include "devstore/devstore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0777)
#endif

static int g_checks;
static int g_failed;

#define CHECK(cond, what)                                                         \
    do                                                                            \
    {                                                                             \
        g_checks++;                                                               \
        if( !(cond) )                                                             \
        {                                                                         \
            g_failed++;                                                           \
            printf("FAIL %s (%s:%d)\n", what, __FILE__, __LINE__);                \
        }                                                                         \
    } while( 0 )

static void
write_text(
    const char* path,
    const char* text,
    size_t size)
{
    FILE* f = fopen(path, "wb");

    if( !f )
    {
        printf("FAIL cannot write %s\n", path);
        exit(1);
    }
    fwrite(text, 1, size, f);
    fclose(f);
}

static void
test_delta(const char* scratch)
{
    struct DevStore_Delta d;
    struct DevStore_Delta back;
    struct DevStore_DeltaGroup cg[2] = { { 2, 6, 'c' }, { 5, 12850, 'a' } };
    struct DevStore_DeltaGroup sg[1] = { { 33, 4001, 'r' } };
    struct DevStore_DeltaRecord cr[1] = { { 9, 3010, 'c', NULL } };
    struct DevStore_DeltaRecord sr[2] = { { 9, 3010, 'c', NULL }, { 9, 16000, 'a', "my new npc" } };
    struct DevStore_DeltaScript sc[1] = { { 512, 'c', "[opnpc1,hans]" } };
    struct DevStore_DeltaSquare sq[1] = { { 50, 50 } };
    struct DevStore_DeltaSquare sp[1] = { { 51, 50 } };
    char* rs[1] = { "the npc register changed: a world restarts on it" };
    char why[256];
    char* text;
    char* again;
    size_t size;
    size_t size2;
    char dir[1200];
    char path[1300];

    memset(&d, 0, sizeof(d));
    d.generation = 7;
    d.parent = 6;
    d.client_group_count = 2;
    d.client_groups = cg;
    d.server_group_count = 1;
    d.server_groups = sg;
    d.client_record_count = 1;
    d.client_records = cr;
    d.server_record_count = 2;
    d.server_records = sr;
    d.script_count = 1;
    d.scripts = sc;
    d.square_count = 1;
    d.squares = sq;
    d.spawn_square_count = 1;
    d.spawn_squares = sp;
    d.restart_count = 1;
    d.restart = rs;
    CHECK(!DevStore_DeltaEmpty(&d), "a delta with rows is not empty");

    text = DevStore_DeltaEncode(&d, &size);
    CHECK(text && strncmp(text, DEVSTORE_DELTA_HEADER "\n", strlen(DEVSTORE_DELTA_HEADER) + 1) == 0,
          "the delta starts with its header");
    CHECK(strstr(text, "server-record 9 16000 a my new npc\n") != NULL, "an added record carries its name");
    CHECK(strstr(text, "server-record 9 3010 c\n") != NULL, "a changed record carries no name");
    CHECK(DevStore_DeltaDecode(text, size, &back, why, sizeof(why)), "the delta decodes");
    CHECK(back.generation == 7 && back.parent == 6, "generation and parent come back");
    CHECK(back.client_group_count == 2 && back.client_groups[1].group == 12850 &&
              back.client_groups[1].change == 'a',
          "client groups come back");
    CHECK(back.server_record_count == 2 && back.server_records[0].name == NULL &&
              back.server_records[1].name && strcmp(back.server_records[1].name, "my new npc") == 0,
          "server records and the name come back");
    CHECK(back.script_count == 1 && strcmp(back.scripts[0].name, "[opnpc1,hans]") == 0,
          "a script's name with a comma comes back");
    CHECK(back.restart_count == 1 && strcmp(back.restart[0], rs[0]) == 0, "the restart sentence comes back");
    again = DevStore_DeltaEncode(&back, &size2);
    CHECK(size2 == size && memcmp(again, text, size) == 0, "decode then encode is the same text");
    ToriMem_Free(ToriMem_ServerContent(), again);
    DevStore_DeltaFree(&back);

    /* Cut short: no end line. */
    CHECK(!DevStore_DeltaDecode(text, size - 4, &back, why, sizeof(why)), "a delta without end is refused");
    CHECK(strstr(why, "end") != NULL, "the refusal says the end is missing");
    {
        const char* bad = DEVSTORE_DELTA_HEADER "\ngeneration 2\nparent 1\nwibble 1\nend\n";

        CHECK(!DevStore_DeltaDecode(bad, strlen(bad), &back, why, sizeof(why)), "an unknown line is refused");
        bad = DEVSTORE_DELTA_HEADER "\nclient-group 2 6 x\nend\n";
        CHECK(!DevStore_DeltaDecode(bad, strlen(bad), &back, why, sizeof(why)), "an unknown change letter is refused");
        bad = "devstore-delta 2\nend\n";
        CHECK(!DevStore_DeltaDecode(bad, strlen(bad), &back, why, sizeof(why)), "another version is refused");
    }

    /* On disk, where DevStore_DeltaLoad looks. */
    snprintf(path, sizeof(path), "%s/" DEVSTORE_DIR, scratch);
    MKDIR(path);
    snprintf(path, sizeof(path), "%s/" DEVSTORE_DIR "/" DEVSTORE_GEN_DIR, scratch);
    MKDIR(path);
    CHECK(DevStore_GenDir(scratch, 7, dir, sizeof(dir)), "the generation folder fits");
    MKDIR(dir);
    snprintf(path, sizeof(path), "%s/" DEVSTORE_DELTA_FILE, dir);
    write_text(path, text, size);
    CHECK(DevStore_DeltaLoad(scratch, 7, &back, why, sizeof(why)), "the delta loads from its folder");
    CHECK(back.square_count == 1 && back.squares[0].x == 50 && back.spawn_squares[0].x == 51,
          "squares and spawn squares come back");
    DevStore_DeltaFree(&back);
    CHECK(!DevStore_DeltaLoad(scratch, 8, &back, why, sizeof(why)), "a generation with no delta does not load");
    ToriMem_Free(ToriMem_ServerContent(), text);

    {
        struct DevStore_Delta empty;

        memset(&empty, 0, sizeof(empty));
        CHECK(DevStore_DeltaEmpty(&empty), "an empty delta is empty");
    }
}

static void
test_request(void)
{
    const char* paths[3] = { "scripts/areas/area_lumbridge/torirs/hans.rs2",
                             "scripts/areas/area_lumbridge/torirs/hans.npc",
                             "maps/torirs/m50_50.jm2 with a space" };
    struct DevStore_Request req;
    struct DevStore_Request back;
    void* storage = NULL;
    char why[256];
    char* text;
    size_t size;

    memset(&req, 0, sizeof(req));
    req.id = 41;
    req.scope = DEVSTORE_SCOPE_SCRIPTS;
    req.flags = DEVSTORE_REQUEST_CATCH_UP;
    req.since = 6;
    req.changed_count = 3;
    req.changed = paths;
    text = DevStore_RequestEncode(&req, &size);
    CHECK(DevStore_RequestDecode(text, size, &back, &storage, why, sizeof(why)), "the request decodes");
    CHECK(back.id == 41 && back.scope == DEVSTORE_SCOPE_SCRIPTS && back.flags == DEVSTORE_REQUEST_CATCH_UP &&
              back.since == 6,
          "the request's fields come back");
    CHECK(back.changed_count == 3 && strcmp(back.changed[2], paths[2]) == 0, "the paths come back, spaces kept");
    ToriMem_Free(ToriMem_ServerContent(), storage);
    CHECK(!DevStore_RequestDecode(text, size - 4, &back, &storage, why, sizeof(why)), "a request without end is refused");
    ToriMem_Free(ToriMem_ServerContent(), text);
    {
        const char* bad = DEVSTORE_REQUEST_HEADER "\nid 1\nflags 64\nend\n";

        CHECK(!DevStore_RequestDecode(bad, strlen(bad), &back, &storage, why, sizeof(why)),
              "an unknown flag is refused");
    }
    text = DevStore_CancelEncode(41, &size);
    CHECK(strcmp(text, DEVSTORE_CANCEL_HEADER "\nid 41\nend\n") == 0, "the cancel block");
    ToriMem_Free(ToriMem_ServerContent(), text);
}

static void
test_answer(void)
{
    struct DevStore_Answer a;
    struct DevStore_Answer back;
    char* rows[2] = { "unbuilt scripts/areas/area_lumbridge/torirs/hans.npc", "unbuilt maps/torirs/m50_50.jm2" };
    char why[256];
    char* text;
    size_t size;

    memset(&a, 0, sizeof(a));
    a.id = 41;
    a.outcome = DEVSTORE_BUILT;
    a.generation = 7;
    a.parent = 6;
    a.total_ms = 812;
    for( int i = 0; i < DEVSTORE_STEP_COUNT; i++ )
        a.step_ms[i] = (uint32_t)(i * 10 + 1);
    snprintf(a.message, sizeof(a.message), "built generation 7: 1 script");
    a.row_count = 2;
    a.rows = rows;
    text = DevStore_AnswerEncode(&a, &size);
    CHECK(DevStore_AnswerDecode(text, size, &back, why, sizeof(why)), "the answer decodes");
    CHECK(back.id == 41 && back.outcome == DEVSTORE_BUILT && back.generation == 7 && back.parent == 6,
          "the answer's numbers come back");
    CHECK(back.total_ms == 812 && back.step_ms[DEVSTORE_STEP_COUNT - 1] == (uint32_t)((DEVSTORE_STEP_COUNT - 1) * 10 + 1),
          "the step times come back");
    CHECK(strcmp(back.message, a.message) == 0, "the message comes back");
    CHECK(back.row_count == 2 && strcmp(back.rows[1], rows[1]) == 0, "the rows come back");
    DevStore_AnswerFree(&back);
    CHECK(!DevStore_AnswerDecode(text, size - 4, &back, why, sizeof(why)), "an answer without end is refused");
    ToriMem_Free(ToriMem_ServerContent(), text);

    a.outcome = DEVSTORE_CANCELLED;
    a.row_count = 0;
    text = DevStore_AnswerEncode(&a, &size);
    CHECK(strstr(text, "outcome cancelled\n") != NULL, "cancelled is spelled cancelled");
    CHECK(DevStore_AnswerDecode(text, size, &back, why, sizeof(why)) && back.outcome == DEVSTORE_CANCELLED,
          "a cancelled answer decodes");
    DevStore_AnswerFree(&back);
    ToriMem_Free(ToriMem_ServerContent(), text);
}

static void
test_paths(const char* scratch)
{
    char dir[1200];
    char path[1300];
    char row[128];
    uint8_t head[16] = { 'D', 'S', 'O', 'V', 1, 0, 0, 0, 9, 1, 0, 0, 0, 0, 0, 0 };

    CHECK(DevStore_Current(scratch) == DEVSTORE_GEN_NONE, "no current file: no generation");
    snprintf(path, sizeof(path), "%s/" DEVSTORE_DIR "/" DEVSTORE_CURRENT_FILE, scratch);
    write_text(path, "7\n", 2);
    CHECK(DevStore_Current(scratch) == 7, "the current generation reads");
    write_text(path, "x\n", 2);
    CHECK(DevStore_Current(scratch) == DEVSTORE_GEN_NONE, "a current file that is not a number is none");

    CHECK(DevStore_HalfDir(scratch, 7, DEVSTORE_HALF_SERVER, dir, sizeof(dir)), "the half folder fits");
    snprintf(path, sizeof(path), "%s/" DEVSTORE_DIR "/" DEVSTORE_GEN_DIR "/7/server", scratch);
    CHECK(strcmp(dir, path) == 0, "the server half is gen/<n>/server");
    CHECK(!DevStore_HalfDir(scratch, 7, DEVSTORE_HALF_CLIENT, dir, 8), "a folder that does not fit says so");

    CHECK(DevStore_HalfDir(scratch, 7, DEVSTORE_HALF_CLIENT, dir, sizeof(dir)), "the client half folder");
    MKDIR(dir);
    CHECK(!DevStore_IsCacheDir(dir), "an empty folder holds no cache");
    CHECK(DevStore_DirGeneration(dir) == DEVSTORE_GEN_NONE, "an empty folder is no generation");
    snprintf(path, sizeof(path), "%s/" DEVSTORE_OVERLAY_FILE, dir);
    write_text(path, (const char*)head, sizeof(head));
    CHECK(DevStore_IsCacheDir(dir), "a folder with an overlay holds a cache");
    CHECK(DevStore_DirGeneration(dir) == 265, "the overlay names its generation");

    CHECK(DevStore_VerifyLoad(scratch, 7, row, sizeof(row)) == DEVSTORE_VERIFY_PENDING, "no verdict yet");
    CHECK(DevStore_GenDir(scratch, 7, dir, sizeof(dir)), "the generation folder");
    snprintf(path, sizeof(path), "%s/" DEVSTORE_VERIFY_FILE, dir);
    {
        const char* v = DEVSTORE_VERIFY_HEADER "\ngeneration 7\nverdict mismatch\nms 9000\n"
                                               "row client idx2 group 9 differs\nrow another\nend\n";

        write_text(path, v, strlen(v) - 4);
        CHECK(DevStore_VerifyLoad(scratch, 7, row, sizeof(row)) == DEVSTORE_VERIFY_PENDING,
              "a verdict being written is pending");
        write_text(path, v, strlen(v));
        CHECK(DevStore_VerifyLoad(scratch, 7, row, sizeof(row)) == DEVSTORE_VERIFY_MISMATCH, "a mismatch reads");
        CHECK(strcmp(row, "client idx2 group 9 differs") == 0, "the first row reads");
    }
}

int
main(
    int argc,
    char** argv)
{
    if( argc < 2 )
    {
        printf("usage: devstore_codec_test <scratch dir>\n");
        return 2;
    }
    MKDIR(argv[1]);
    test_delta(argv[1]);
    test_request();
    test_answer();
    test_paths(argv[1]);
    printf("devstore codec: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

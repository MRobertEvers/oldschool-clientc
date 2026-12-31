/*
 * The script debugger's pure parts: the halt registry and the DAP JSON.
 *
 * No world, no cache, no socket -- `make -C src test-torirsserver-debug`.
 * The VM half (breakpoints, stepping) is tested in serverscript/test/ss_vm_test.c.
 */

#include "torirsserver/torirs_server_debug_halt.h"
#include "torirsserver/torirs_server_debug_json.h"
#include "torirsserver/torirs_server_zone.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;

#define CHECK(cond, msg)                                                       \
    do                                                                         \
    {                                                                          \
        if( cond )                                                             \
            printf("  ok   %s\n", (msg));                                      \
        else                                                                   \
        {                                                                      \
            printf("  FAIL %s (%s:%d)\n", (msg), __FILE__, __LINE__);          \
            g_fail++;                                                          \
        }                                                                      \
    } while( 0 )

/* Instance 7 owns the map square at tiles 6400..6463 x 64..127. */
static int
fake_instance_of(int x, int z)
{
    return (x >> 6) == 100 && (z >> 6) == 1 ? 7 : 0;
}

static void
test_halt_zones(void)
{
    struct ToriRSServerDebugHalt halt;
    int lumbridge = ToriRSServer_ZoneIndex(3222, 3218, 0);
    int i;

    printf("halt: zones\n");
    ToriRSServer_DebugHaltInit(&halt, fake_instance_of);

    CHECK(!halt.any, "nothing is held at start");
    CHECK(!ToriRSServer_DebugHaltIs(&halt, 3222, 3218, 0), "and nothing is halted");

    ToriRSServer_DebugHaltHoldZone(&halt, lumbridge, 100);
    CHECK(ToriRSServer_DebugHaltIs(&halt, 3222, 3218, 0), "a held zone is halted");
    CHECK(ToriRSServer_DebugHaltIs(&halt, 3216, 3216, 0), "every tile of it");
    CHECK(ToriRSServer_DebugHaltIs(&halt, 3223, 3223, 0), "to its far corner");
    CHECK(!ToriRSServer_DebugHaltIs(&halt, 3224, 3218, 0), "the next zone east is not");
    CHECK(!ToriRSServer_DebugHaltIs(&halt, 3222, 3218, 1), "nor the level above");
    CHECK(ToriRSServer_DebugHaltZoneSince(&halt, lumbridge) == 100, "it remembers when it halted");

    /* Two threads in one zone: the first to go does not resume it. */
    CHECK(ToriRSServer_DebugHaltHoldZone(&halt, lumbridge, 105) == 2, "a second holder counts");
    CHECK(ToriRSServer_DebugHaltZoneSince(&halt, lumbridge) == 100,
          "and does not move the halt's start");
    CHECK(ToriRSServer_DebugHaltReleaseZone(&halt, lumbridge) == 1, "one release leaves one hold");
    CHECK(ToriRSServer_DebugHaltIs(&halt, 3222, 3218, 0), "still halted");
    CHECK(ToriRSServer_DebugHaltReleaseZone(&halt, lumbridge) == 0, "the last release");
    CHECK(!ToriRSServer_DebugHaltIs(&halt, 3222, 3218, 0), "resumes it");
    CHECK(!halt.any, "and the fast path is back");

    /* Churn: many zones in and out, through tombstones and a rehash. */
    for( i = 0; i < 500; i++ )
        ToriRSServer_DebugHaltHoldZone(&halt, ToriRSServer_ZoneIndex(3000 + i * 8, 3200, 0), 1);
    for( i = 0; i < 500; i += 2 )
        ToriRSServer_DebugHaltReleaseZone(&halt, ToriRSServer_ZoneIndex(3000 + i * 8, 3200, 0));
    {
        int right = 1;

        for( i = 0; i < 500; i++ )
        {
            int want = (i % 2) == 1;

            if( ToriRSServer_DebugHaltIs(&halt, 3000 + i * 8, 3200, 0) != want )
                right = 0;
        }
        CHECK(right, "500 zones held, half released: exactly the other half halted");
        CHECK(halt.live == 250, "the live count agrees");
    }
    for( i = 1; i < 500; i += 2 )
        ToriRSServer_DebugHaltReleaseZone(&halt, ToriRSServer_ZoneIndex(3000 + i * 8, 3200, 0));
    CHECK(!halt.any, "all released: nothing held");

    ToriRSServer_DebugHaltFree(&halt);
}

static void
test_halt_instance_and_world(void)
{
    struct ToriRSServerDebugHalt halt;

    printf("halt: instance and world\n");
    ToriRSServer_DebugHaltInit(&halt, fake_instance_of);

    ToriRSServer_DebugHaltHoldInstance(&halt, 7);
    CHECK(ToriRSServer_DebugHaltIs(&halt, 6410, 70, 0), "a tile of the held instance is halted");
    CHECK(ToriRSServer_DebugHaltIs(&halt, 6463, 127, 3), "on every level, to its corner");
    CHECK(!ToriRSServer_DebugHaltIs(&halt, 6464, 70, 0), "the square beside it is not");
    CHECK(!ToriRSServer_DebugHaltIs(&halt, 3222, 3218, 0), "nor the normal world");
    ToriRSServer_DebugHaltReleaseInstance(&halt, 7);
    CHECK(!ToriRSServer_DebugHaltIs(&halt, 6410, 70, 0), "released, it runs");

    ToriRSServer_DebugHaltHoldWorld(&halt);
    CHECK(ToriRSServer_DebugHaltIs(&halt, 3222, 3218, 0), "a world hold halts the world");
    CHECK(ToriRSServer_DebugHaltIs(&halt, 6410, 70, 2), "instances included");
    ToriRSServer_DebugHaltReleaseWorld(&halt);
    CHECK(!halt.any, "and lets go of it");

    ToriRSServer_DebugHaltFree(&halt);
}

static void
test_json(void)
{
    static const char* text =
        "{\"seq\":3,\"type\":\"request\",\"command\":\"setBreakpoints\","
        "\"arguments\":{\"source\":{\"name\":\"dough.rs2\",\"path\":\"C:\\\\c\\\\dough.rs2\"},"
        "\"breakpoints\":[{\"line\":12},{\"line\":-4,\"condition\":\"$x \\u003e 1\"}],"
        "\"lines\":[],\"sourceModified\":false,\"ratio\":1.5e3}}";
    static struct ToriRSServerDJson doc;
    struct ToriRSServerDJsonOut out;
    char buffer[128];
    int bps;

    printf("dap json\n");

    CHECK(ToriRSServer_DJsonParse(&doc, text, strlen(text)), "a DAP request parses");
    CHECK(ToriRSServer_DJsonInt(&doc, ToriRSServer_DJsonGet(&doc, 0, "seq"), -1) == 3, "seq");
    CHECK(ToriRSServer_DJsonString(&doc, ToriRSServer_DJsonGet(&doc, 0, "command"), buffer,
                                   sizeof(buffer)) &&
              strcmp(buffer, "setBreakpoints") == 0,
          "command");
    CHECK(ToriRSServer_DJsonString(&doc, ToriRSServer_DJsonPath(&doc, 0, "arguments.source.path"),
                                   buffer, sizeof(buffer)) &&
              strcmp(buffer, "C:\\c\\dough.rs2") == 0,
          "a nested path, unescaped");
    bps = ToriRSServer_DJsonPath(&doc, 0, "arguments.breakpoints");
    CHECK(ToriRSServer_DJsonLength(&doc, bps) == 2, "two breakpoints");
    CHECK(ToriRSServer_DJsonInt(&doc, ToriRSServer_DJsonGet(&doc, ToriRSServer_DJsonAt(&doc, bps, 1),
                                                            "line"),
                                0) == -4,
          "the second's (negative) line");
    CHECK(ToriRSServer_DJsonString(&doc,
                                   ToriRSServer_DJsonGet(&doc, ToriRSServer_DJsonAt(&doc, bps, 1),
                                                         "condition"),
                                   buffer, sizeof(buffer)) &&
              strcmp(buffer, "$x > 1") == 0,
          "a \\u escape decodes");
    CHECK(ToriRSServer_DJsonLength(&doc, ToriRSServer_DJsonPath(&doc, 0, "arguments.lines")) == 0,
          "an empty array");
    CHECK(ToriRSServer_DJsonBool(&doc, ToriRSServer_DJsonPath(&doc, 0, "arguments.sourceModified"),
                                 1) == 0,
          "false");
    CHECK(ToriRSServer_DJsonPath(&doc, 0, "arguments.nope") == -1, "a missing key is -1");
    CHECK(ToriRSServer_DJsonPath(&doc, 0, "arguments.ratio") >= 0, "an exponent parses");
    CHECK(!ToriRSServer_DJsonParse(&doc, "{\"a\":1,}", 8), "a trailing comma is refused");
    CHECK(!ToriRSServer_DJsonParse(&doc, "{\"a\":1} x", 9), "trailing junk is refused");
    CHECK(!ToriRSServer_DJsonParse(&doc, "{\"a\":\"open", 10), "an open string is refused");

    ToriRSServer_DJsonOutInit(&out);
    ToriRSServer_DJsonObjBegin(&out, NULL);
    ToriRSServer_DJsonStr(&out, "type", "event");
    ToriRSServer_DJsonObjBegin(&out, "body");
    ToriRSServer_DJsonStr(&out, "output", "say \"hi\"\n");
    ToriRSServer_DJsonArrBegin(&out, "ids");
    ToriRSServer_DJsonNum(&out, NULL, 1);
    ToriRSServer_DJsonNum(&out, NULL, -2);
    ToriRSServer_DJsonArrEnd(&out);
    ToriRSServer_DJsonBoolOut(&out, "ok", 1);
    ToriRSServer_DJsonObjEnd(&out);
    ToriRSServer_DJsonObjEnd(&out);
    CHECK(strcmp(out.data, "{\"type\":\"event\",\"body\":{\"output\":\"say \\\"hi\\\"\\u000a\","
                           "\"ids\":[1,-2],\"ok\":true}}") == 0,
          "the writer's commas, nesting and escapes");
    CHECK(ToriRSServer_DJsonParse(&doc, out.data, out.len), "and what it writes parses back");
    ToriRSServer_DJsonOutFree(&out);
}

int
main(void)
{
    test_halt_zones();
    test_halt_instance_and_world();
    test_json();
    if( g_fail )
    {
        printf("debug test: %d FAILED\n", g_fail);
        return 1;
    }
    printf("debug test: all passed\n");
    return 0;
}

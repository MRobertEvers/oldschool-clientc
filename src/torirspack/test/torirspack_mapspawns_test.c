/*
 * The mapspawns index on data this test writes under $TMPDIR: no cache, no
 * content tree.
 *
 *   make -C src PLATFORM_OBJ_BASE=<objdir> test-torirspack-mapspawns
 *
 *   - the byte format: a round trip with rows whose squares interleave their
 *     order, the exact bytes of a small square, and every malformed form the
 *     decoder must refuse;
 *   - the composition: walk order across directories, rows across squares,
 *     a suppression in one file removing a spawn another (later) file makes,
 *     `event=` names interned in the order met, a `#<id>` row, a world's own
 *     spawn folders' rows after the tree's, and the per-file ranges;
 *   - the index through RSCache_PackBuild and back (TorirsPack_MapSpawnsRead),
 *     compared row by row;
 *   - the build's refusals, each with its file and line: an unknown npc, obj
 *     or `#<id>`, a malformed row, an npc row with a count, a level, a row
 *     before any header, a section that is neither, an event on an obj
 *     section, an over-long event name, a 33rd event, a tile off the map.
 */
#include "torirspack_mapspawns.h"
#include "torirspack_policy.h"
#include "torirspack_server.h"

#include "rscache_packbuild.h"
#include "rscache_packrevconfig.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                                    \
    do                                                                                 \
    {                                                                                  \
        g_checks++;                                                                    \
        if( !(cond) )                                                                  \
        {                                                                              \
            g_failures++;                                                              \
            fprintf(stderr, "%s:%d: FAILED: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                              \
    } while( 0 )

static char g_dir[512];

static void
put(
    const char* rel,
    const char* text)
{
    char path[1024];
    FILE* out;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    for( char* c = path + strlen(g_dir) + 1; *c; c++ )
    {
        if( *c == '/' )
        {
            *c = '\0';
            mkdir(path, 0755);
            *c = '/';
        }
    }
    out = fopen(path, "wb");
    if( !out )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    fputs(text, out);
    fclose(out);
}

static void
npc(
    struct ToriRSServerMapNpcSpawn* row,
    int id,
    int x,
    int z,
    int level,
    int event)
{
    row->npc_id = id;
    row->x = x;
    row->z = z;
    row->level = level;
    row->event = event;
}

/* ---- the byte format -------------------------------------------------------- */

static int
decode(
    const struct ToriRSMapSpawnsEncoded* e,
    struct ToriRSMapSpawns* out,
    char* why,
    size_t why_size)
{
    return ToriRSMapSpawns_Decode(e->info, e->info_size, e->square_count, e->square_ids,
                                  (const uint8_t* const*)e->squares, e->square_sizes, out, why,
                                  why_size);
}

static void
test_format(void)
{
    struct ToriRSMapSpawns in;
    struct ToriRSMapSpawns back;
    struct ToriRSMapSpawnsEncoded e;
    struct ToriRSServerMapNpcSpawn npcs[4];
    struct ToriRSServerMapObjSpawn objs[2];
    struct ToriRSMapSpawnsFile files[2];
    char why[256];
    /* square 50_50 (12850): npc order 0 and 2, obj order 1 */
    static const uint8_t square_50_50[] = {
        0, 0, 0, 2,                                         /* 2 npcs */
        0, 0, 0, 0, 0, 0, 0, 7, 0x0C, 0x80, 0x0C, 0x80, 0, 0xFF, /* #0: 7 at 3200 3200 0 */
        0, 0, 0, 2, 0x01, 0, 0, 0, 0x0C, 0x81, 0x0C, 0x82, 1, 0, /* #2: 0x01000000, event 0 */
        0, 0, 0, 1,                                         /* 1 obj */
        0, 0, 0, 1, 0, 0, 0, 9, 0, 0, 0, 3, 0x0C, 0x83, 0x0C, 0x84, 2, /* #1: 9 x3 */
    };

    memset(&in, 0, sizeof(in));
    npc(&npcs[0], 7, 3200, 3200, 0, -1);
    npc(&npcs[1], 8, 3264, 3200, 3, -1);       /* square 51_50 */
    npc(&npcs[2], 0x01000000, 3201, 3202, 1, 0); /* a server-only id, back in 50_50 */
    npc(&npcs[3], 8, 0, 16383, 0, 1);          /* the map's corner: 0_255 */
    objs[0].obj_id = 5;
    objs[0].count = 1;
    objs[0].x = 3264;
    objs[0].z = 3200;
    objs[0].level = 0;
    objs[1].obj_id = 9;
    objs[1].count = 3;
    objs[1].x = 3203;
    objs[1].z = 3204;
    objs[1].level = 2;
    in.npcs = npcs;
    in.npc_count = 4;
    in.objs = objs;
    in.obj_count = 2;
    ToriRSSpawnText_EventIntern(&in.events, "fest");
    ToriRSSpawnText_EventIntern(&in.events, "yule");
    memset(files, 0, sizeof(files));
    files[0].path = (char*)"a/m50_50.spawn";
    files[0].npc_count = 3;
    files[0].obj_count = 1;
    files[1].path = (char*)"world/x.spawn";
    files[1].npc_first = 3;
    files[1].npc_count = 1;
    files[1].obj_first = 1;
    files[1].obj_count = 1;
    in.files = files;
    in.file_count = 2;
    in.suppression_rows = 3;
    in.suppressed = 2;

    ToriRSMapSpawns_Encode(&in, &e);
    CHECK(e.square_count == 3);
    CHECK(e.square_count == 3 && e.square_ids[0] == 255 && e.square_ids[1] == 12850 &&
          e.square_ids[2] == 13106);
    CHECK(e.square_count == 3 && e.square_sizes[1] == sizeof(square_50_50) &&
          memcmp(e.squares[1], square_50_50, sizeof(square_50_50)) == 0);
    CHECK(decode(&e, &back, why, sizeof(why)));
    CHECK(back.npc_count == 4 && back.obj_count == 2);
    CHECK(back.npc_count == 4 && memcmp(back.npcs, npcs, sizeof(npcs)) == 0);
    CHECK(back.obj_count == 2 && memcmp(back.objs, objs, sizeof(objs)) == 0);
    CHECK(back.events.count == 2 && strcmp(back.events.names[1], "yule") == 0);
    CHECK(back.file_count == 2 && strcmp(back.files[1].path, "world/x.spawn") == 0 &&
          back.files[1].npc_first == 3 && back.files[1].obj_first == 1);
    CHECK(back.suppression_rows == 3 && back.suppressed == 2);
    ToriRSMapSpawns_Free(&back);

    /* Refusals. Each corrupts one byte or length and restores it. */
    {
        uint8_t* sq = e.squares[1];
        uint8_t keep;

        /* a version this reader does not read */
        e.info[3] = 1;
        CHECK(!decode(&e, &back, why, sizeof(why)) && strstr(why, "version"));
        e.info[3] = 2;
        /* the header cut short */
        e.info_size = 20;
        CHECK(!decode(&e, &back, why, sizeof(why)));
        e.info_size += 0;
        /* restore by re-encoding below */
        ToriRSMapSpawns_EncodedFree(&e);
        ToriRSMapSpawns_Encode(&in, &e);
        sq = e.squares[1];
        /* an order repeated (row #2 says it is #0) */
        keep = sq[4 + 14 + 3];
        sq[4 + 14 + 3] = 0;
        CHECK(!decode(&e, &back, why, sizeof(why)) && strstr(why, "out of place"));
        sq[4 + 14 + 3] = keep;
        /* a row on a tile outside its square */
        keep = sq[4 + 8];
        sq[4 + 8] = 0x0D; /* x 3200 -> 3456 */
        CHECK(!decode(&e, &back, why, sizeof(why)));
        sq[4 + 8] = keep;
        /* level 4 */
        keep = sq[4 + 12];
        sq[4 + 12] = 4;
        CHECK(!decode(&e, &back, why, sizeof(why)));
        sq[4 + 12] = keep;
        /* an event past the names */
        keep = sq[4 + 14 + 13];
        sq[4 + 14 + 13] = 2;
        CHECK(!decode(&e, &back, why, sizeof(why)));
        sq[4 + 14 + 13] = keep;
        /* a square cut short, and one with bytes after its rows */
        e.square_sizes[1]--;
        CHECK(!decode(&e, &back, why, sizeof(why)) && strstr(why, "cut short"));
        e.square_sizes[1]++;
        /* a square missing: its rows are nowhere */
        e.square_count = 2;
        CHECK(!decode(&e, &back, why, sizeof(why)));
        e.square_count = 3;
        /* squares not ascending */
        e.square_ids[0] = 20000;
        CHECK(!decode(&e, &back, why, sizeof(why)));
        e.square_ids[0] = 255;
        /* an obj count of 0 */
        keep = sq[sizeof(square_50_50) - 6];
        sq[sizeof(square_50_50) - 6] = 0;
        CHECK(!decode(&e, &back, why, sizeof(why)));
        sq[sizeof(square_50_50) - 6] = keep;
        /* untouched, it still decodes */
        CHECK(decode(&e, &back, why, sizeof(why)));
        ToriRSMapSpawns_Free(&back);
    }
    ToriRSMapSpawns_EncodedFree(&e);
}

/* ---- the composition and the build ----------------------------------------- */

struct Loaded
{
    struct TorirsPack_Policy policy;
    struct RSCache_PackRevPolicy rs;
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
};

static void
load(
    struct Loaded* l,
    const char* rel)
{
    struct RSCache_PackRevLoadOptions options;
    char path[1024];

    memset(l, 0, sizeof(*l));
    TorirsPack_PolicyInit(&l->policy, &l->rs);
    memset(&options, 0, sizeof(options));
    options.policy = &l->rs;
    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    l->result = RSCache_PackRevLoad(path, &options, &l->config, &l->err);
    if( l->result != RSCACHE_PACKREV_OK )
        fprintf(stderr, "load %s: %s\n", rel, l->err.message);
}

static void
unload(struct Loaded* l)
{
    RSCache_PackRevFree(&l->config);
    TorirsPack_PolicyFree(&l->policy);
}

static void
write_world(void)
{
    put("w/pack_revconfig_w.ini",
        "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = none\n"
        "[dat2_pack:server]\nmaster_index = 255\n2 = 2_server.pack\n"
        "34 = 34_mapspawns.pack\n");
    put("w/2_server.pack", "9 = npc @ npc.compack npc.server.compack\n"
                           "10 = obj @ obj.compack\n");
    put("w/34_mapspawns.pack", "0 = spawns\n1 = spawn_squares\n");
    put("w/npc.compack", "0=hans\n1=man\n3=guard\n");
    put("w/npc.server.compack", "bank_ghost\n");
    put("w/obj.compack", "526=bones\n995=coins\n");

    /* The list's order is the load order; the files it does not name
     * (notes.txt, .hidden/h.spawn) are not read. */
    put("t/server/scripts/a/m50_50.spawn",
        "// the generated square\n"
        "==== NPC ====\n"
        "man          3200 3200 0\n"
        "hans         3264 3200 0   // square 51_50\n"
        "-guard       3201 3201 0   // removes sub/x.spawn's guard\n"
        "\n"
        "==== OBJ ====\n"
        "bones        3205 3205 0 5\n");
    put("t/server/scripts/a/sub/x.spawn",
        "==== NPC event=fest ====\n"
        "guard        3201 3201 0\n"
        "man          3202 3200 1\n"
        "==== OBJ ====\n"
        "bones        3205 3205 0\n"
        "coins        3205 3205 0 100\n");
    put("t/server/scripts/b.spawn",
        "==== NPC ====\n"
        "hans         3200 3264 0\n"
        "#1           3203 3203 0\n"
        "bank_ghost   3203 3204 0\n"
        "==== NPC event=yule ====\n"
        "man          3204 3204 0\n"
        "==== NPC event=fest ====\n"
        "guard        3206 3206 0\n");
    put("t/server/scripts/notes.txt", "==== NPC ====\nnobody 1 1 0\n");
    put("t/server/scripts/.hidden/h.spawn", "==== NPC ====\nnobody 1 1 0\n");
    put("t/world1/l.spawn", "==== NPC event=worldfest ====\nhans 3210 3210 0\n");
    put("t/world2/l.spawn", "==== NPC ====\nman 3211 3211 0\n");
    put("t/pack/w/spawn.packsources",
        "// the world's spawn files, in load order\n"
        "server/scripts/a/m50_50.spawn\n"
        "server/scripts/a/sub/x.spawn\n"
        "server/scripts/b.spawn\n"
        "world1/l.spawn\n"
        "world2/l.spawn\n");
}

static int
npc_is(
    const struct ToriRSMapSpawns* s,
    int i,
    int id,
    int x,
    int z,
    int level,
    const char* event)
{
    const struct ToriRSServerMapNpcSpawn* r;

    if( i >= s->npc_count )
        return 0;
    r = &s->npcs[i];
    if( r->npc_id != id || r->x != x || r->z != z || r->level != level )
        return 0;
    return event ? (r->event >= 0 && strcmp(s->events.names[r->event], event) == 0)
                 : r->event == -1;
}

static void
test_collect_and_build(void)
{
    struct Loaded l;
    struct ToriRSMapSpawns text;
    struct ToriRSMapSpawns index;
    struct TorirsPack_MapSpawnsStats stats;
    struct TorirsPack_Errors errors;
    struct TorirsPack_Sources sources;
    struct ToriRSMapSpawnsEncoded encoded;
    struct TorirsPack_Server* server;
    struct RSCache_PackStamp stamp;
    struct RSCache_PackRevError err;
    char content[700];
    char list[760];
    char out_dir[700];
    uint32_t crc = 0;
    int squares = 0;
    int output;

    write_world();
    load(&l, "w/pack_revconfig_w.ini");
    CHECK(l.result == RSCACHE_PACKREV_OK);
    if( l.result != RSCACHE_PACKREV_OK )
        return;
    output = RSCache_PackRevOutputNamed(&l.config, "server");
    snprintf(content, sizeof(content), "%s/t", g_dir);
    snprintf(list, sizeof(list), "%s/pack/w/spawn.packsources", content);
    memset(&errors, 0, sizeof(errors));
    CHECK(TorirsPack_MapSpawnsCollect(&l.config, output, content, list, &text, &stats, &errors));
    for( int e = 0; e < errors.count; e++ )
        fprintf(stderr, "  %s:%d: %s\n", errors.list[e].file, errors.list[e].line,
                errors.list[e].message);
    CHECK(errors.count == 0);
    CHECK(stats.files == 5);
    CHECK(stats.npc_rows == 11);
    CHECK(stats.obj_rows == 3);
    CHECK(stats.suppression_rows == 1);
    CHECK(stats.suppressed == 1);
    CHECK(stats.unmatched == 0);
    /* The roster, in the text loader's order. */
    CHECK(text.npc_count == 10);
    CHECK(npc_is(&text, 0, 1, 3200, 3200, 0, NULL));
    CHECK(npc_is(&text, 1, 0, 3264, 3200, 0, NULL));
    CHECK(npc_is(&text, 2, 1, 3202, 3200, 1, "fest")); /* the guard before it is gone */
    CHECK(npc_is(&text, 3, 0, 3200, 3264, 0, NULL));
    CHECK(npc_is(&text, 4, 1, 3203, 3203, 0, NULL)); /* #1 */
    CHECK(npc_is(&text, 5, 0x01000000, 3203, 3204, 0, NULL)); /* server-only */
    CHECK(npc_is(&text, 6, 1, 3204, 3204, 0, "yule"));
    CHECK(npc_is(&text, 7, 3, 3206, 3206, 0, "fest"));
    CHECK(npc_is(&text, 8, 0, 3210, 3210, 0, "worldfest"));
    CHECK(npc_is(&text, 9, 1, 3211, 3211, 0, NULL));
    CHECK(text.events.count == 3 && strcmp(text.events.names[0], "fest") == 0 &&
          strcmp(text.events.names[1], "yule") == 0 &&
          strcmp(text.events.names[2], "worldfest") == 0);
    /* The objs, a stack of three on one tile in file order. */
    CHECK(text.obj_count == 3);
    CHECK(text.obj_count == 3 && text.objs[0].obj_id == 526 && text.objs[0].count == 5 &&
          text.objs[1].obj_id == 526 && text.objs[1].count == 1 && text.objs[2].obj_id == 995 &&
          text.objs[2].count == 100);
    /* Files in list order, each named by its line, ranges after the
     * suppression. */
    CHECK(text.file_count == 5);
    if( text.file_count == 5 )
    {
        CHECK(strcmp(text.files[0].path, "server/scripts/a/m50_50.spawn") == 0);
        CHECK(strcmp(text.files[1].path, "server/scripts/a/sub/x.spawn") == 0);
        CHECK(strcmp(text.files[2].path, "server/scripts/b.spawn") == 0);
        CHECK(strcmp(text.files[3].path, "world1/l.spawn") == 0);
        CHECK(strcmp(text.files[4].path, "world2/l.spawn") == 0);
        CHECK(text.files[1].npc_first == 2 && text.files[1].npc_count == 1);
        CHECK(text.files[1].obj_first == 1 && text.files[1].obj_count == 2);
        CHECK(text.files[2].npc_first == 3 && text.files[2].npc_count == 5);
        CHECK(text.files[4].npc_first == 9 && text.files[4].npc_count == 1);
    }

    /* Through the server output and back. */
    memset(&sources, 0, sizeof(sources));
    snprintf(sources.content, sizeof(sources.content), "%s", content);
    snprintf(sources.spawns, sizeof(sources.spawns), "%s", list);
    snprintf(out_dir, sizeof(out_dir), "%s/server", g_dir);
    mkdir(out_dir, 0755);
    server = TorirsPack_ServerNew(&l.config, output);
    CHECK(TorirsPack_MapSpawnsAdd(server, &l.config, output, &sources, &encoded));
    RSCache_PackStampInit(&stamp, "pack_revconfig_test", l.config.hash, 0, "wide=", 5);
    CHECK(TorirsPack_ServerBuild(server, &stamp, out_dir, &crc, &err));
    if( err.message[0] )
        fprintf(stderr, "build: %s\n", err.message);
    TorirsPack_ServerFree(server);
    ToriRSMapSpawns_EncodedFree(&encoded);
    CHECK(TorirsPack_MapSpawnsRead(out_dir, &index, &squares));
    CHECK(squares == 3); /* 50_50, 51_50 and 50_51 (hans at 3200 3264) */
    CHECK(TorirsPack_MapSpawnsCompare(&text, &index, stdout) == 0);
    ToriRSMapSpawns_Free(&index);
    ToriRSMapSpawns_Free(&text);
    TorirsPack_ErrorsFree(&errors);

    /* A layout whose server output lists no mapspawns group refuses the
     * groups the build gathered. */
    put("w2/pack_revconfig_w2.ini",
        "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = none\n"
        "[dat2_pack:server]\nmaster_index = 255\n2 = 2_server.pack\n");
    put("w2/2_server.pack", "9 = npc @ ../w/npc.compack ../w/npc.server.compack\n"
                            "10 = obj @ ../w/obj.compack\n");
    {
        struct Loaded l2;

        load(&l2, "w2/pack_revconfig_w2.ini");
        CHECK(l2.result == RSCACHE_PACKREV_OK);
        if( l2.result == RSCACHE_PACKREV_OK )
        {
            snprintf(out_dir, sizeof(out_dir), "%s/server2", g_dir);
            mkdir(out_dir, 0755);
            server = TorirsPack_ServerNew(&l2.config, 0);
            CHECK(TorirsPack_MapSpawnsAdd(server, &l2.config, 0, &sources, &encoded));
            CHECK(!TorirsPack_ServerBuild(server, &stamp, out_dir, &crc, &err));
            TorirsPack_ServerFree(server);
            ToriRSMapSpawns_EncodedFree(&encoded);
        }
        unload(&l2);
    }
    unload(&l);
}

/* The spawn list: its order is the load order (a reversed list, a reversed
 * roster); the retired forms and a list that is wrong stop the collect with
 * one error naming the list's line. */
static void
test_list(void)
{
    static const struct
    {
        const char* text;
        const char* says;
    } bad[] = {
        { "server/scripts/b.spawn\nserver/scripts/a/\n",
          "spawn.packsources:2: \"server/scripts/a/\" names a folder" },
        { "server/scripts/b.spawn\nserver/scripts/a/m50_50.spawn -> world1/l.spawn\n",
          "spawn.packsources:2: `server/scripts/a/m50_50.spawn -> world1/l.spawn` swaps one file" },
        { "server/scripts/b.spawn\nserver/scripts/a/m.rs2\n", "is not a .spawn file" },
        { "server/scripts/b.spawn\n// again\nserver/scripts/b.spawn\n",
          "spawn.packsources:3: server/scripts/b.spawn is named twice (first on line 1)" },
    };
    struct Loaded l;
    struct ToriRSMapSpawns text;
    struct TorirsPack_MapSpawnsStats stats;
    struct TorirsPack_Errors errors;
    char content[700];
    char list[760];
    int output;

    write_world();
    load(&l, "w/pack_revconfig_w.ini");
    CHECK(l.result == RSCACHE_PACKREV_OK);
    if( l.result != RSCACHE_PACKREV_OK )
        return;
    output = RSCache_PackRevOutputNamed(&l.config, "server");
    snprintf(content, sizeof(content), "%s/t", g_dir);
    snprintf(list, sizeof(list), "%s/pack/w/spawn.packsources", content);
    put("t/pack/w/spawn.packsources", "world2/l.spawn\nworld1/l.spawn\n");
    memset(&errors, 0, sizeof(errors));
    CHECK(TorirsPack_MapSpawnsCollect(&l.config, output, content, list, &text, &stats, &errors));
    CHECK(text.npc_count == 2 && npc_is(&text, 0, 1, 3211, 3211, 0, NULL) &&
          npc_is(&text, 1, 0, 3210, 3210, 0, "worldfest"));
    TorirsPack_ErrorsFree(&errors);
    ToriRSMapSpawns_Free(&text);
    for( int b = 0; b < (int)(sizeof(bad) / sizeof(bad[0])); b++ )
    {
        put("t/pack/w/spawn.packsources", bad[b].text);
        memset(&errors, 0, sizeof(errors));
        CHECK(!TorirsPack_MapSpawnsCollect(&l.config, output, content, list, &text, &stats, &errors));
        CHECK(errors.count == 1 && strstr(errors.list[0].message, bad[b].says) != NULL);
        if( errors.count >= 1 && !strstr(errors.list[0].message, bad[b].says) )
            fprintf(stderr, "  expected `%s`, got %s\n", bad[b].says, errors.list[0].message);
        TorirsPack_ErrorsFree(&errors);
        ToriRSMapSpawns_Free(&text);
    }
    unload(&l);
}

/* One bad file: the collect fails with exactly one error at `line` of it,
 * whose message holds `says`. */
static void
refused(
    struct Loaded* l,
    const char* text,
    int line,
    const char* says)
{
    struct ToriRSMapSpawns out;
    struct TorirsPack_MapSpawnsStats stats;
    struct TorirsPack_Errors errors;
    char content[700];
    char list[760];
    char rel[64];
    int ok;

    snprintf(rel, sizeof(rel), "bad/server/scripts/bad.spawn");
    put(rel, text);
    put("bad/spawn.packsources", "server/scripts/bad.spawn\n");
    snprintf(content, sizeof(content), "%s/bad", g_dir);
    snprintf(list, sizeof(list), "%s/spawn.packsources", content);
    memset(&errors, 0, sizeof(errors));
    ok = TorirsPack_MapSpawnsCollect(&l->config, 0, content, list, &out, &stats, &errors);
    CHECK(!ok);
    CHECK(errors.count == 1);
    if( errors.count >= 1 )
    {
        const char* file = errors.list[0].file;
        size_t length = strlen(file);

        CHECK(length > 10 && strcmp(file + length - 10, "/bad.spawn") == 0);
        CHECK(errors.list[0].line == line);
        CHECK(strstr(errors.list[0].message, says) != NULL);
        if( errors.list[0].line != line || !strstr(errors.list[0].message, says) )
            fprintf(stderr, "  expected line %d `%s`, got %s:%d: %s\n", line, says, file,
                    errors.list[0].line, errors.list[0].message);
    }
    TorirsPack_ErrorsFree(&errors);
    ToriRSMapSpawns_Free(&out);
}

static void
test_refusals(void)
{
    struct Loaded l;
    char many[4096];
    size_t at = 0;

    load(&l, "w/pack_revconfig_w.ini");
    CHECK(l.result == RSCACHE_PACKREV_OK);
    if( l.result != RSCACHE_PACKREV_OK )
        return;
    refused(&l, "==== NPC ====\nman 3200 3200 0\nnobody 3200 3200 0\n", 3,
            "`nobody` is not an npc the server output lists");
    refused(&l, "==== OBJ ====\nrocks 3200 3200 0 1\n", 2,
            "`rocks` is not an obj the server output lists");
    /* an npc's name in an obj section is not an obj */
    refused(&l, "==== OBJ ====\nman 3200 3200 0\n", 2, "`man` is not an obj");
    refused(&l, "==== NPC ====\n#2 3200 3200 0\n", 2, "`#2` is not an npc");
    refused(&l, "==== NPC ====\n#x2 3200 3200 0\n", 2, "is not a valid #id");
    refused(&l, "// header\n==== NPC ====\nman 3200 x 0\n", 3, "expected `<name> <x> <z> <level>`");
    refused(&l, "==== OBJ ====\nbones 3200\n", 2, "expected `<name> <x> <z> <level> [count]`");
    refused(&l, "==== NPC ====\nman 3200 3200 0 2\n", 2, "an npc spawn has no count");
    refused(&l, "==== NPC ====\nman 3200 3200 4\n", 2, "level 4 is not 0..3");
    refused(&l, "==== OBJ ====\nbones 3200 3200 0 0\n", 2, "count 0 is not at least 1");
    refused(&l, "==== NPC ====\n- 3200 3200 0\n", 2, "a suppression row names nothing");
    refused(&l, "man 3200 3200 0\n", 1, "before any ==== NPC ==== / ==== OBJ ==== header");
    refused(&l, "==== LOC ====\n", 1, "sections and nothing else");
    refused(&l, "==== OBJ event=fest ====\n", 1, "only npc sections take an event");
    refused(&l, "==== NPC event=a_name_of_thirty_two_characters_ ====\n", 1,
            "an event name is 1..31 characters");
    refused(&l, "==== NPC event= ====\n", 1, "an event name is 1..31 characters");
    refused(&l, "==== NPC ====\nman 3200 16384 0\n", 2, "off the map");
    refused(&l, "==== OBJ ====\nbones -1 3200 0\n", 2, "off the map");
    /* a 33rd event name */
    for( int e = 0; e < 33; e++ )
        at += (size_t)snprintf(many + at, sizeof(many) - at, "==== NPC event=e%d ====\n", e);
    refused(&l, many, 33, "more than 32 world events");
    unload(&l);
}

int
main(void)
{
    const char* tmp = getenv("TMPDIR");
    char command[700];

    snprintf(g_dir, sizeof(g_dir), "%s/torirspack_mapspawns_test_%d", tmp && *tmp ? tmp : "/tmp",
             (int)getpid());
    mkdir(g_dir, 0755);
    test_format();
    test_collect_and_build();
    test_list();
    test_refusals();
    snprintf(command, sizeof(command), "rm -rf '%s'", g_dir);
    if( system(command) != 0 )
        fprintf(stderr, "could not remove %s\n", g_dir);
    printf("torirspack mapspawns: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

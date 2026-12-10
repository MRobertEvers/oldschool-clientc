/*
 * The pack revconfig (rscache_packrevconfig.h): the layout of both caches, the
 * nested config groups and their one namespace, the server band's ids and the
 * stamp. No cache needed: the files are written here, under /tmp.
 */

#include "rscache.h"
#include "rscache_test.h"

#include "rscache_packrevconfig.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_dir[256];

static void
put(
    const char* name,
    const char* text)
{
    char path[512];
    FILE* file;

    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    file = fopen(path, "wb");
    if( !file )
    {
        perror(path);
        exit(2);
    }
    fputs(text, file);
    fclose(file);
}

static const char k_revconfig[] =
    "; a test layout\n"
    "[pack]\n"
    "revision = 243\n"
    "epoch = dat2\n"
    "\n"
    "[dat2_pack:client]\n"
    "master_index = 255\n"
    "2 = 2_configs.pack\n"
    "7 = 7_models.pack\n"
    "\n"
    "[dat2_pack:server]\n"
    "master_index = 255\n"
    "2  = 2_configs.server.pack   ; the same groups, server records\n"
    "7  = 7_models.pack\n"
    "24 = 24_scripts.pack\n";

static void
write_tree(const char* server_names)
{
    put("pack_revconfig_osrs243.ini", k_revconfig);
    put("2_configs.pack", "16 = varp @ varp.compack\n10 = obj @ obj.compack\n");
    put("2_configs.server.pack",
        "16 = varp @ varp.compack varp.server.compack\n"
        "10 = obj  @ obj.compack\n");
    put("7_models.pack", "// models\n11=npc/fairy2_broken_leg_head\n12=npc/other\n");
    put("24_scripts.pack", "0 = scripts/all\n");
    put("varp.compack", "0=varp0_mcannon\n1672=varp1672_blah\n");
    put("varp.server.compack", server_names);
    put("obj.compack", "995=coins\n1277=bronze_sword\n");
}

static int
parse_fails(
    const char* text,
    const char* want)
{
    struct RSCache_PackRevConfig config;
    char err[256] = "";
    int ok = RSCache_PackRevParse(text, strlen(text), ".", &config, err, sizeof(err));

    RSCache_PackRevFree(&config);
    if( ok )
        return 0;
    if( !strstr(err, want) )
    {
        printf("    error '%s' does not say '%s'\n", err, want);
        return 0;
    }
    return 1;
}

static int
pack_fails(
    const char* text,
    int server,
    const char* want)
{
    struct RSCache_PackRevIndex index;
    char err[256] = "";
    int ok;

    memset(&index, 0, sizeof(index));
    index.pack = "test.pack";
    ok = RSCache_PackRevParsePack(text, strlen(text), server, &index, err, sizeof(err));
    for( int g = 0; g < index.group_count; g++ )
    {
        free(index.groups[g].name);
        for( int t = 0; t < index.groups[g].table_count; t++ )
            free(index.groups[g].tables[t]);
        free(index.groups[g].tables);
    }
    free(index.groups);
    if( ok )
        return 0;
    if( !strstr(err, want) )
    {
        printf("    error '%s' does not say '%s'\n", err, want);
        return 0;
    }
    return 1;
}

static int
names_fail(
    const char* compack,
    const char* server,
    const char* want)
{
    struct RSCache_PackRevGroup group;
    char* tables[2] = { "varp.compack", "varp.server.compack" };
    const char* texts[2] = { compack, server };
    size_t lengths[2] = { strlen(compack), strlen(server) };
    char err[256] = "";
    int ok;

    memset(&group, 0, sizeof(group));
    group.name = "varp";
    group.table_count = 2;
    group.tables = tables;
    ok = RSCache_PackRevBuildNames(&group, texts, lengths, NULL, 0, err, sizeof(err));
    for( int i = 0; i < group.name_count; i++ )
        free(group.names[i].name);
    free(group.names);
    free(group.by_id);
    if( ok )
        return 0;
    if( !strstr(err, want) )
    {
        printf("    error '%s' does not say '%s'\n", err, want);
        return 0;
    }
    return 1;
}

int
main(void)
{
    snprintf(g_dir, sizeof(g_dir), "/tmp/test_packrevconfig.%d", (int)getpid());
    mkdir(g_dir, 0755);

    RSCACHE_TEST_GROUP("layout: both outputs, their indexes and master index");
    {
        struct RSCache_PackRevConfig config;
        char err[256] = "";

        RSCACHE_CHECK(RSCache_PackRevParse(k_revconfig, strlen(k_revconfig), "/x", &config, err,
                                           sizeof(err)));
        RSCACHE_CHECK_EQ(config.revision, 243);
        RSCACHE_CHECK(config.outputs[RSCACHE_PACKREV_CLIENT].present);
        RSCACHE_CHECK(config.outputs[RSCACHE_PACKREV_SERVER].present);
        RSCACHE_CHECK_EQ(config.outputs[RSCACHE_PACKREV_CLIENT].index_count, 2);
        RSCACHE_CHECK_EQ(config.outputs[RSCACHE_PACKREV_SERVER].index_count, 3);
        RSCACHE_CHECK_EQ((int)config.outputs[RSCACHE_PACKREV_SERVER].master_index, 255);
        /* The comment after a line is not part of its pack file's name. */
        RSCACHE_CHECK_STR_EQ(
            RSCache_PackRevIndexFind(&config, RSCACHE_PACKREV_SERVER, 2)->pack,
            "2_configs.server.pack");
        RSCACHE_CHECK(RSCache_PackRevIndexFind(&config, RSCACHE_PACKREV_CLIENT, 24) == NULL);
        RSCACHE_CHECK_STR_EQ(config.dir, "/x");
        RSCache_PackRevFree(&config);
    }

    RSCACHE_TEST_GROUP("layout: what a revconfig may not say");
    RSCACHE_CHECK(parse_fails("[pack]\nrevision = 1\nepoch = dat1\n", "dat2 caches only"));
    RSCACHE_CHECK(parse_fails("[pack]\nrevision = 1\n", "no [dat2_pack:client]"));
    RSCACHE_CHECK(parse_fails("[pack]\nepoch = dat2\n[dat2_pack:client]\nmaster_index = 255\n",
                              "no revision"));
    RSCACHE_CHECK(parse_fails("[pack]\nrevision = 1\n[dat2_pack:client]\n2 = a.pack\n",
                              "no master_index"));
    RSCACHE_CHECK(parse_fails(
        "[pack]\nrevision = 1\n[dat2_pack:client]\nmaster_index = 255\n2 = a\n2 = b\n", "twice"));
    RSCACHE_CHECK(parse_fails(
        "[pack]\nrevision = 1\n[dat2_pack:client]\nmaster_index = 255\n255 = a\n",
        "is the master index"));
    RSCACHE_CHECK(parse_fails("[pack]\nrevision = 1\n[dat2_pack:other]\n", "unknown section"));
    RSCACHE_CHECK(parse_fails(
        "[pack]\nrevision = 1\n[dat2_pack:client]\nmaster_index = 255\nmodels = a\n",
        "an index line"));

    RSCACHE_TEST_GROUP("pack files: asset groups and `@` config groups");
    {
        static const char text[] = "16 = varp @ varp.compack varp.server.compack\n"
                                   "11=npc/fairy2_broken_leg_head\n";
        struct RSCache_PackRevIndex index;
        char err[256] = "";

        memset(&index, 0, sizeof(index));
        index.pack = "2_configs.server.pack";
        RSCACHE_CHECK(
            RSCache_PackRevParsePack(text, strlen(text), 1, &index, err, sizeof(err)));
        RSCACHE_CHECK_EQ(index.group_count, 2);
        RSCACHE_CHECK_STR_EQ(index.groups[0].name, "varp");
        RSCACHE_CHECK_EQ(index.groups[0].table_count, 2);
        RSCACHE_CHECK_STR_EQ(index.groups[0].tables[1], "varp.server.compack");
        RSCACHE_CHECK_STR_EQ(index.groups[1].name, "npc/fairy2_broken_leg_head");
        RSCACHE_CHECK_EQ(index.groups[1].table_count, 0);
        index.pack = NULL;
        for( int g = 0; g < index.group_count; g++ )
        {
            free(index.groups[g].name);
            for( int t = 0; t < index.groups[g].table_count; t++ )
                free(index.groups[g].tables[t]);
            free(index.groups[g].tables);
        }
        free(index.groups);
    }
    RSCACHE_CHECK(pack_fails("16 = varp @ varp.server.compack\n", 0, "cannot hold"));
    RSCACHE_CHECK(pack_fails("16 = varp @\n", 1, "names no table"));
    RSCACHE_CHECK(pack_fails("16 = varp @ varp.txt\n", 1, "not a .compack"));
    RSCACHE_CHECK(pack_fails("16 = a\n16 = b\n", 1, "twice"));

    RSCACHE_TEST_GROUP("names: one namespace; server names take the band, sorted");
    {
        struct RSCache_PackRevConfig config;
        struct RSCache_PackRevGroup* varp;
        char err[512] = "";
        char path[512];

        write_tree("zz_last\nbankpin_code\n// a comment\nmock_zone_clock\n");
        snprintf(path, sizeof(path), "%s/pack_revconfig_osrs243.ini", g_dir);
        RSCACHE_CHECK(RSCache_PackRevLoad(path, NULL, &config, err, sizeof(err)));
        if( err[0] )
            printf("    %s\n", err);
        varp = RSCache_PackRevGroupNamed(RSCache_PackRevIndexFind(&config, RSCACHE_PACKREV_SERVER, 2),
                                         "varp");
        RSCACHE_CHECK(varp != NULL);
        if( varp )
        {
            RSCACHE_CHECK_EQ(varp->name_count, 5);
            RSCACHE_CHECK_EQ((long)RSCache_PackRevNameFind(varp, "varp1672_blah")->id, 1672L);
            RSCACHE_CHECK_EQ((long)RSCache_PackRevNameFind(varp, "bankpin_code")->id,
                             (long)RSCACHE_PACKREV_SERVER_BASE);
            RSCACHE_CHECK_EQ((long)RSCache_PackRevNameFind(varp, "mock_zone_clock")->id,
                             (long)RSCACHE_PACKREV_SERVER_BASE + 1);
            RSCACHE_CHECK_EQ((long)RSCache_PackRevNameFind(varp, "zz_last")->id,
                             (long)RSCACHE_PACKREV_SERVER_BASE + 2);
            RSCACHE_CHECK(RSCache_PackRevNameFind(varp, "zz_last")->server_only);
            RSCACHE_CHECK(!RSCache_PackRevNameFind(varp, "varp0_mcannon")->server_only);
            RSCACHE_CHECK_STR_EQ(RSCache_PackRevIdFind(varp, 0)->name, "varp0_mcannon");
            RSCACHE_CHECK(RSCache_PackRevIdFind(varp, 5) == NULL);
            RSCACHE_CHECK(RSCache_PackRevNameFind(varp, "nosuch") == NULL);
        }
        /* The client's varp group holds the client names only. */
        varp = RSCache_PackRevGroupNamed(RSCache_PackRevIndexFind(&config, RSCACHE_PACKREV_CLIENT, 2),
                                         "varp");
        RSCACHE_CHECK(varp != NULL && varp->name_count == 2);
        RSCACHE_CHECK(varp != NULL && RSCache_PackRevNameFind(varp, "bankpin_code") == NULL);
        RSCache_PackRevFree(&config);
    }
    RSCACHE_CHECK(names_fail("1=a\n", "a\n", "one namespace"));
    RSCACHE_CHECK(names_fail("1=a\n", "b=5\n", "names only"));
    RSCACHE_CHECK(names_fail("1=a\n1=b\n", "c\n", "id 1 is both"));
    RSCACHE_CHECK(names_fail("16777216=a\n", "c\n", "server band"));
    RSCACHE_CHECK(names_fail("1=a b\n", "c\n", "no spaces"));

    RSCACHE_TEST_GROUP("names: build state keeps an id; a new name never takes a spent one");
    {
        struct RSCache_PackRevConfig config;
        struct RSCache_PackRevGroup* varp;
        char err[512] = "";
        char path[512];
        char* state;
        size_t state_length = 0;
        uint32_t clock_id;
        uint32_t last_id;

        write_tree("zz_last\nbankpin_code\nmock_zone_clock\n");
        snprintf(path, sizeof(path), "%s/pack_revconfig_osrs243.ini", g_dir);
        RSCACHE_CHECK(RSCache_PackRevLoad(path, NULL, &config, err, sizeof(err)));
        varp = RSCache_PackRevGroupNamed(RSCache_PackRevIndexFind(&config, RSCACHE_PACKREV_SERVER, 2),
                                         "varp");
        state = RSCache_PackRevStateWrite(varp, &state_length);
        RSCACHE_CHECK(strstr(state, "bankpin_code=16777216\n") != NULL);
        RSCACHE_CHECK(strstr(state, "varp0_mcannon") == NULL);
        clock_id = RSCache_PackRevNameFind(varp, "mock_zone_clock")->id;
        last_id = RSCache_PackRevNameFind(varp, "zz_last")->id;
        snprintf(path, sizeof(path), "%s/2.16.ids", g_dir);
        {
            FILE* file = fopen(path, "wb");
            fwrite(state, 1, state_length, file);
            fclose(file);
        }
        RSCache_PackRevStateFree(state);
        RSCache_PackRevFree(&config);

        /* `aaa_new` sorts first and bankpin_code is gone: on a clean build
         * every id after it would move; with the state none does. */
        write_tree("zz_last\naaa_new\nmock_zone_clock\n");
        snprintf(path, sizeof(path), "%s/pack_revconfig_osrs243.ini", g_dir);
        RSCACHE_CHECK(RSCache_PackRevLoad(path, g_dir, &config, err, sizeof(err)));
        varp = RSCache_PackRevGroupNamed(RSCache_PackRevIndexFind(&config, RSCACHE_PACKREV_SERVER, 2),
                                         "varp");
        RSCACHE_CHECK_EQ((long)RSCache_PackRevNameFind(varp, "mock_zone_clock")->id, (long)clock_id);
        RSCACHE_CHECK_EQ((long)RSCache_PackRevNameFind(varp, "zz_last")->id, (long)last_id);
        RSCACHE_CHECK_EQ((long)RSCache_PackRevNameFind(varp, "aaa_new")->id, (long)last_id + 1);
        RSCache_PackRevFree(&config);
    }

    RSCACHE_TEST_GROUP("hash: follows every file the layout reaches");
    {
        struct RSCache_PackRevConfig a;
        struct RSCache_PackRevConfig b;
        char err[512] = "";
        char path[512];

        snprintf(path, sizeof(path), "%s/2.16.ids", g_dir);
        remove(path);
        write_tree("bankpin_code\n");
        snprintf(path, sizeof(path), "%s/pack_revconfig_osrs243.ini", g_dir);
        RSCACHE_CHECK(RSCache_PackRevLoad(path, NULL, &a, err, sizeof(err)));
        RSCACHE_CHECK(RSCache_PackRevLoad(path, NULL, &b, err, sizeof(err)));
        RSCACHE_CHECK(a.hash == b.hash);
        RSCache_PackRevFree(&b);
        put("obj.compack", "995=coins\n1277=bronze_sword\n1278=bronze_sword2\n");
        RSCACHE_CHECK(RSCache_PackRevLoad(path, NULL, &b, err, sizeof(err)));
        RSCACHE_CHECK(a.hash != b.hash);
        RSCache_PackRevFree(&a);
        RSCache_PackRevFree(&b);

        /* A missing table names itself. */
        snprintf(path, sizeof(path), "%s/varp.server.compack", g_dir);
        remove(path);
        snprintf(path, sizeof(path), "%s/pack_revconfig_osrs243.ini", g_dir);
        RSCACHE_CHECK(!RSCache_PackRevLoad(path, NULL, &a, err, sizeof(err)));
        RSCACHE_CHECK(strstr(err, "varp.server.compack") != NULL);
        RSCache_PackRevFree(&a);
    }

    RSCACHE_TEST_GROUP("stamp: text round trip, match, master crc");
    {
        struct RSCache_PackStamp stamp = { 0x0123456789abcdefull, 0xdeadbeefu };
        struct RSCache_PackStamp back;
        struct RSCache_PackStamp other;
        char text[256];
        static const uint8_t master[] = { 0, 0, 0, 0, 3, 1, 2, 3 };
        int n = RSCache_PackStampWrite(&stamp, text, sizeof(text));

        RSCACHE_CHECK(n > 0 && (size_t)n < sizeof(text));
        RSCACHE_CHECK(strstr(text, "revconfig_hash = 0123456789abcdef\n") != NULL);
        RSCACHE_CHECK(RSCache_PackStampParse(text, (size_t)n, &back));
        RSCACHE_CHECK(RSCache_PackStampMatch(&stamp, &back));
        other = stamp;
        other.client_master_crc ^= 1;
        RSCACHE_CHECK(!RSCache_PackStampMatch(&stamp, &other));
        RSCACHE_CHECK(!RSCache_PackStampParse("revconfig_hash = 0123456789abcdef\n", 34, &back));
        RSCACHE_CHECK(!RSCache_PackStampParse("revconfig_hash = xyz\nclient_master_crc = 1\n",
                                              43, &back));
        RSCACHE_CHECK(RSCache_PackStampMasterCrc(master, sizeof(master)) ==
                      RSCache_PackStampMasterCrc(master, sizeof(master)));
        RSCACHE_CHECK(RSCache_PackStampMasterCrc(master, sizeof(master)) !=
                      RSCache_PackStampMasterCrc(master, sizeof(master) - 1));
    }

    {
        char command[600];

        snprintf(command, sizeof(command), "rm -rf %s", g_dir);
        if( system(command) != 0 )
            printf("    could not remove %s\n", g_dir);
    }
    return rscache_test_report("packrevconfig");
}

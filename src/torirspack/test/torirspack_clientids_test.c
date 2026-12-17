/*
 * torirspack client-ids: the body decoding it judges client records by
 * (torirspack_clientids.h). A param key is read out of a client obj body,
 * the highest key a 24-bit field holds, and
 * a record that carries no params has none.
 */
#include "torirspack_clientids.h"

#include <rscache.h>
#include <rscache_nameids.h>

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

static int g_checks;
static char g_dir[256];
static int g_failed;

#define CHECK(cond)                                                                    \
    do                                                                                 \
    {                                                                                  \
        g_checks++;                                                                    \
        if( !(cond) )                                                                  \
        {                                                                              \
            g_failed++;                                                                \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
        }                                                                              \
    } while( 0 )

static const char*
write_file(
    const char* rel,
    const char* text)
{
    static char path[512];
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    f = fopen(path, "wb");
    if( !f )
        return path;
    fputs(text, f);
    fclose(f);
    return path;
}

/* A world's own table (pack/torirs/<ns>.pack), read by the one reader
 * (RSCache_NameIdsLoadTable): it restates every name the world packs, the
 * revision's in their order first, so a restated name has the revision's id;
 * its pins are the records its client ships, its bare names its own
 * server-only records, numbered in the band by their place among the bare
 * lines. */
static void
test_world_table(void)
{
    struct RSCache_NameIds tree;
    struct RSCache_NameIds ids;
    char path[512];
    char err[1024];
    const struct RSCache_NameId* row;

    snprintf(g_dir, sizeof(g_dir), "/tmp/torirspack_nametable_%d", (int)getpid());
    mkdir(g_dir, 0755);
    snprintf(path, sizeof(path), "%s/pack", g_dir);
    mkdir(path, 0755);
    /* The tree names its revision, t: its tables are in pack/t/. */
    snprintf(path, sizeof(path), "%s/pack/t", g_dir);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/pack/torirs", g_dir);
    mkdir(path, 0755);
    write_file("meta.ini", "[cache]\nrev_name = t\n[worlds]\nlist = t torirs\n");
    write_file("pack/t/varp.pack", "varp_torirs_a\nvarp_torirs_b\n");

    CHECK(RSCache_NameIdsLoad(g_dir, "varp", &tree, err, (int)sizeof(err)));
    CHECK(tree.count == 2 && tree.rows[1].id == RSCACHE_SERVER_ONLY_BAND + 1);

    CHECK(RSCache_NameIdsLoadTable(write_file("pack/torirs/varp.pack",
                                              "varp_torirs_a\nvarp_torirs_b\n// the world's varps\n"
                                              "4000=varp_world_client\nvarp_torirs_world_quest // server-only\n"),
                                   "varp", &ids, err, (int)sizeof(err)));
    CHECK(ids.count == 4);
    row = RSCache_NameIdsFind(&ids, "varp_torirs_world_quest");
    CHECK(row && !row->pinned && row->id == RSCACHE_SERVER_ONLY_BAND + 2);
    row = RSCache_NameIdsFind(&ids, "varp_world_client");
    CHECK(row && row->pinned && row->id == 4000 && row->line == 4);
    row = RSCache_NameIdsFind(&ids, "varp_torirs_b");
    CHECK(row && row->id == tree.rows[1].id);
    RSCache_NameIdsFree(&ids);
    RSCache_NameIdsFree(&tree);

    CHECK(RSCache_NameIdsLoadTable(write_file("pack/torirs/npc.pack", "27407=thistle_greyfang\n27408=thistle_shepherd\n"),
                                   "npc", &ids, err, (int)sizeof(err)));
    row = RSCache_NameIdsFind(&ids, "thistle_shepherd");
    CHECK(row && row->pinned && row->id == 27408);
    RSCache_NameIdsFree(&ids);

    err[0] = '\0';
    CHECK(!RSCache_NameIdsLoadTable(write_file("pack/torirs/loc.pack", "100=a\nb\n"), "loc", &ids, err,
                                    (int)sizeof(err)));
    CHECK(strstr(err, "loc.pack:2") && strstr(err, "not pinned"));
    CHECK(ids.count == 0 && ids.rows == NULL);

    err[0] = '\0';
    CHECK(!RSCache_NameIdsLoadTable(write_file("pack/torirs/obj.pack", "100=a\n100=b\n"), "obj", &ids, err,
                                    (int)sizeof(err)));
    CHECK(strstr(err, "obj.pack:2") != NULL);

    err[0] = '\0';
    CHECK(!RSCache_NameIdsLoadTable(write_file("pack/torirs/enum.pack", "x=y\n"), "enum", &ids, err,
                                    (int)sizeof(err)));
    CHECK(strstr(err, "enum.pack:1") != NULL);

    err[0] = '\0';
    CHECK(!RSCache_NameIdsLoadTable("/nonexistent_dir_for_test/inv.pack", "inv", &ids, err, (int)sizeof(err)));
    CHECK(strstr(err, "does not exist") != NULL);
}

/* The backstop (docs/PACK_REVCONFIG.md, "One id table per world and type"):
 * worlds on one revision restate one another, so a name has one id and an id
 * one name in every table of them; a world on another revision is not
 * compared. */
static void
test_restated(void)
{
    struct RSCache_NameIds ids;
    char path[512];
    char err[1024];
    static const char* const folders[] = { "pack/t", "pack/w1", "pack/w2", "pack/o" };

    for( size_t i = 0; i < sizeof(folders) / sizeof(folders[0]); i++ )
    {
        snprintf(path, sizeof(path), "%s/%s", g_dir, folders[i]);
        mkdir(path, 0755);
    }
    write_file("meta.ini", "[cache]\nrev_name = t\n[worlds]\nlist = o t w1 w2\n");
    write_file("pack/t/pack_revconfig_t.ini", "[sources]\nrev = t\n");
    write_file("pack/w1/pack_revconfig_w1.ini", "[pack]\n[sources]\ncontent = ../..\nrev = t ; on t\n");
    write_file("pack/w2/pack_revconfig_w2.ini", "[sources]\nrev = t\n");
    write_file("pack/o/pack_revconfig_o.ini", "[sources]\nrev = o\n");
    write_file("pack/t/npc.pack", "0=hans\n1=man\n");
    write_file("pack/w2/npc.pack", "0=hans\n1=man\n5=ours\n6=theirs\n");
    /* Another revision's ids are its own. */
    write_file("pack/o/npc.pack", "0=npc_0\n1=hans\n");

    CHECK(RSCache_NameIdsLoadTable(write_file("pack/w1/npc.pack", "0=hans\n1=man\n5=ours\n"), "npc", &ids,
                                   err, (int)sizeof(err)));
    snprintf(path, sizeof(path), "%s/pack/w1/npc.pack", g_dir);
    CHECK(RSCache_NameIdsCheckRestated(g_dir, "w1", "npc", &ids, path, err, (int)sizeof(err)));
    RSCache_NameIdsFree(&ids);

    /* A name the other world gives another id. */
    CHECK(RSCache_NameIdsLoadTable(write_file("pack/w1/npc.pack", "0=hans\n2=man\n"), "npc", &ids, err,
                                   (int)sizeof(err)));
    err[0] = '\0';
    CHECK(!RSCache_NameIdsCheckRestated(g_dir, "w1", "npc", &ids, path, err, (int)sizeof(err)));
    CHECK(strstr(err, "w1/npc.pack:2") && strstr(err, "`man` is 2 here and 1 in")
          && (strstr(err, "t/npc.pack:2") || strstr(err, "w2/npc.pack:2")));
    RSCache_NameIdsFree(&ids);

    /* An id the other world pins to another name. */
    CHECK(RSCache_NameIdsLoadTable(write_file("pack/w1/npc.pack", "0=hans\n1=man\n6=mine\n"), "npc", &ids,
                                   err, (int)sizeof(err)));
    err[0] = '\0';
    CHECK(!RSCache_NameIdsCheckRestated(g_dir, "w1", "npc", &ids, path, err, (int)sizeof(err)));
    CHECK(strstr(err, "w1/npc.pack:3") && strstr(err, "id 6 is `mine` here and `theirs` in")
          && strstr(err, "w2/npc.pack:4"));
    RSCache_NameIdsFree(&ids);
}

int
main(void)
{
    struct RSCache profile = RSCache_ProfileForIdentity(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2,
                                                        243, RSCACHE_QUIRK_NONE);
    int32_t keys[8];
    int32_t values[8];
    uint8_t kinds[8];
    /* An obj with two params, both in osrs243's 3-byte key: a small one and
     * the largest the field holds. */
    static const uint8_t obj_two[] = {
        249, 2,
        RSCACHE_PARAM_INT, 0x00, 0x00, 0x10, 0, 0, 0, 7,
        RSCACHE_PARAM_INT, 0xFF, 0xFF, 0xFF, 0, 0, 0, 9,
        0,
    };
    /* An obj with no params. */
    static const uint8_t obj_none[] = { 0 };
    int count;

    CHECK(profile.rev != 0);
    count = TorirsPack_BodyParams(&profile, RSCACHE_DAT2_CONFIG_KIND_OBJECT, obj_two,
                                  (int)sizeof(obj_two), keys, values, kinds, 8);
    CHECK(count == 2);
    CHECK(count == 2 && keys[0] == 0x10 && values[0] == 7 && kinds[0] == RSCACHE_PARAM_INT);
    CHECK(count == 2 && keys[1] == 0x00FFFFFF && values[1] == 9);
    count = TorirsPack_BodyParams(&profile, RSCACHE_DAT2_CONFIG_KIND_OBJECT, obj_none,
                                  (int)sizeof(obj_none), keys, values, kinds, 8);
    CHECK(count == 0);
    CHECK(TorirsPack_BodyParams(&profile, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, obj_none,
                                (int)sizeof(obj_none), keys, values, kinds, 8) == -1);
    test_world_table();
    test_restated();
    printf("torirspack client-ids: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

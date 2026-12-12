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

/* A world's own table (configs/torirs/<ns>.names), read last with the
 * tree's by the one reader (RSCache_NameIdsLoadWorld): its pins are the
 * records its client ships, its unpinned names its own server-only records,
 * numbered after the tree's so the tree's ids never depend on it. */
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
    write_file("meta.ini", "[cache]\nrev_name = t\n");
    snprintf(path, sizeof(path), "%s/configs", g_dir);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/configs/torirs", g_dir);
    mkdir(path, 0755);
    write_file("configs/torirs/.revision", "torirs\n");
    write_file("pack/t/varp.names", "varp_torirs_a\nvarp_torirs_b\n");
    write_file("pack/t/npc.names", "server_npc\n");

    CHECK(RSCache_NameIdsLoad(g_dir, "varp", &tree, err, (int)sizeof(err)));
    CHECK(tree.count == 2 && tree.rows[1].id == RSCACHE_SERVER_ONLY_BAND + 1);

    CHECK(RSCache_NameIdsLoadWorld(g_dir, "varp",
                                   write_file("configs/torirs/varp.names",
                                              "// the world's varps\n4000=varp_world_client\n"
                                              "varp_torirs_world_quest // server-only\n"),
                                   &ids, err, (int)sizeof(err)));
    CHECK(ids.count == 4);
    row = RSCache_NameIdsFind(&ids, "varp_torirs_world_quest");
    CHECK(row && row->lane == RSCACHE_NAMEIDS_WORLD && !row->pinned &&
          row->id == RSCACHE_SERVER_ONLY_BAND + 2);
    row = RSCache_NameIdsFind(&ids, "varp_world_client");
    CHECK(row && row->lane == RSCACHE_NAMEIDS_WORLD && row->pinned && row->id == 4000 && row->line == 2);
    row = RSCache_NameIdsFind(&ids, "varp_torirs_b");
    CHECK(row && row->lane == -1 && row->id == tree.rows[1].id);
    RSCache_NameIdsFree(&ids);
    RSCache_NameIdsFree(&tree);

    CHECK(RSCache_NameIdsLoadWorld(g_dir, "npc",
                                   write_file("configs/torirs/npc.names",
                                              "27407=thistle_greyfang\n27408=thistle_shepherd\n"),
                                   &ids, err, (int)sizeof(err)));
    row = RSCache_NameIdsFind(&ids, "thistle_shepherd");
    CHECK(row && row->pinned && row->id == 27408);
    RSCache_NameIdsFree(&ids);

    err[0] = '\0';
    CHECK(!RSCache_NameIdsLoadWorld(g_dir, "loc", write_file("configs/torirs/loc.names", "100=a\nb\n"),
                                    &ids, err, (int)sizeof(err)));
    CHECK(strstr(err, "loc.names:2") && strstr(err, "loc record ships"));
    CHECK(ids.count == 0 && ids.rows == NULL);

    err[0] = '\0';
    CHECK(!RSCache_NameIdsLoadWorld(g_dir, "obj", write_file("configs/torirs/obj.names", "100=a\n100=b\n"),
                                    &ids, err, (int)sizeof(err)));
    CHECK(strstr(err, "obj.names:2") != NULL);

    err[0] = '\0';
    CHECK(!RSCache_NameIdsLoadWorld(g_dir, "enum", write_file("configs/torirs/enum.names", "x=y\n"),
                                    &ids, err, (int)sizeof(err)));
    CHECK(strstr(err, "enum.names:1") != NULL);

    err[0] = '\0';
    CHECK(!RSCache_NameIdsLoadWorld(g_dir, "inv", "/nonexistent_dir_for_test/inv.names", &ids, err,
                                    (int)sizeof(err)));
    CHECK(strstr(err, "does not exist") != NULL);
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
    printf("torirspack client-ids: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

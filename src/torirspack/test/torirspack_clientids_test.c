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
write_table(
    const char* file,
    const char* text)
{
    static char path[512];
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", g_dir, file);
    f = fopen(path, "wb");
    if( !f )
        return path;
    fputs(text, f);
    fclose(f);
    return path;
}

/* A world's own table (configs/torirs/<ns>.names): pinned lines only, each
 * name and id once, read by the one line rule (RSCache_NameTableLoad). */
static void
test_world_table(void)
{
    struct RSCache_NameIds ids;
    char err[1024];

    snprintf(g_dir, sizeof(g_dir), "/tmp/torirspack_nametable_%d", (int)getpid());
    mkdir(g_dir, 0755);

    CHECK(RSCache_NameTableLoad(write_table("npc.names",
                                            "// the world's npcs\n27407=thistle_greyfang\n"
                                            "27408=thistle_shepherd // a note\n\n"),
                                "npc", &ids, err, (int)sizeof(err)));
    CHECK(ids.count == 2);
    CHECK(ids.count == 2 && ids.rows[0].id == 27407 && strcmp(ids.rows[0].name, "thistle_greyfang") == 0);
    CHECK(ids.count == 2 && ids.rows[1].pinned && ids.rows[1].lane == -1 && ids.rows[1].line == 3);
    CHECK(ids.high_water == 27408);
    CHECK(RSCache_NameIdsFind(&ids, "thistle_shepherd") != NULL);
    RSCache_NameIdsFree(&ids);

    err[0] = '\0';
    CHECK(!RSCache_NameTableLoad(write_table("loc.names", "100=a\nb\n"), "loc", &ids, err,
                                 (int)sizeof(err)));
    CHECK(strstr(err, "loc.names:2") && strstr(err, "not pinned"));
    CHECK(ids.count == 0 && ids.rows == NULL);

    err[0] = '\0';
    CHECK(!RSCache_NameTableLoad(write_table("obj.names", "100=a\n100=b\n"), "obj", &ids, err,
                                 (int)sizeof(err)));
    CHECK(strstr(err, "obj.names:2") != NULL);

    err[0] = '\0';
    CHECK(!RSCache_NameTableLoad(write_table("enum.names", "x=y\n"), "enum", &ids, err,
                                 (int)sizeof(err)));
    CHECK(strstr(err, "enum.names:1") != NULL);

    err[0] = '\0';
    snprintf(g_dir, sizeof(g_dir), "/nonexistent_dir_for_test");
    CHECK(!RSCache_NameTableLoad("/nonexistent_dir_for_test/npc.names", "npc", &ids, err,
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

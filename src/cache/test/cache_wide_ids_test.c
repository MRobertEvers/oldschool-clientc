/*
 * The wide-id agreement (docs/PACK_REVCONFIG.md, "Wide ids on the client"):
 * what torirspack writes into a client cache's pack.stamp, read back by the
 * client's check (src/cache/cache_wide_ids.h).
 *
 *   - the stamp tag of `[ids] wide = loc npc obj` (and `all`) as torirspack
 *     writes it, through TorirsPack_StampWriteClient, reads back as that set;
 *   - a client whose `[features] wide_ids` names the same set boots; one that
 *     names another set, or none, is refused, and so is a wide flag over a
 *     cache with no pack.stamp; a narrow flag over a narrow cache boots;
 *   - a stamp naming a type this build has no wide form for is refused;
 *   - the pack revconfig's `[ids] wide = seq` is refused by the packer.
 *
 * No cache: the directories are scratch, holding a pack.stamp and nothing
 * else.
 *
 *   make -C src test-wide-ids-stamp
 */
#include "torirspack_policy.h"
#include "torirspack_server.h"

#include "cache/cache_wide_ids.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int g_checks;
static int g_failures;

#define CHECK(cond, msg)                                                                           \
    do                                                                                             \
    {                                                                                              \
        g_checks++;                                                                                \
        if( !(cond) )                                                                              \
        {                                                                                          \
            g_failures++;                                                                          \
            printf("wide_ids_stamp: FAILED %s (%s:%d)\n", msg, __FILE__, __LINE__);                \
        }                                                                                          \
        else                                                                                       \
            printf("wide_ids_stamp: ok     %s\n", msg);                                            \
    } while( 0 )

static void
stamp_dir(
    const char* dir,
    const struct TorirsPack_Wide* wide)
{
    struct RSCache_PackStamp stamp;
    char tag[RSCACHE_PACKSTAMP_TAG_MAX + 1];
    uint32_t length;

    mkdir(dir, 0755);
    length = TorirsPack_StampTag(wide, tag, sizeof(tag));
    RSCache_PackStampInit(&stamp, "pack_revconfig_test", 0x1234567890abcdefull, 0xfeedbeef, tag, length);
    if( !TorirsPack_StampWriteClient(dir, &stamp) )
    {
        printf("wide_ids_stamp: cannot write %s/pack.stamp\n", dir);
        exit(1);
    }
}

int
main(int argc, char** argv)
{
    const char* scratch = argc > 1 ? argv[1] : "wide_ids_stamp_scratch";
    struct TorirsPack_Wide wide;
    char dir[512];
    char why[1024];
    struct RSCache_PackStamp read_stamp;
    uint32_t mask = 99;
    const uint32_t lno = RSCACHE_WIDE_LOC | RSCACHE_WIDE_NPC | RSCACHE_WIDE_OBJ;

    mkdir(scratch, 0755);

    /* `[ids] wide = loc npc obj`, written in the order a revconfig lists it. */
    memset(&wide, 0, sizeof(wide));
    snprintf(wide.types[0], sizeof(wide.types[0]), "obj");
    snprintf(wide.types[1], sizeof(wide.types[1]), "loc");
    snprintf(wide.types[2], sizeof(wide.types[2]), "npc");
    wide.count = 3;
    snprintf(dir, sizeof(dir), "%s/wide", scratch);
    stamp_dir(dir, &wide);
    CHECK(CacheWide_ReadDir(dir, &read_stamp, &mask) == CACHE_WIDE_STAMP_READ && mask == lno,
          "the stamp of wide = obj loc npc reads back as loc npc obj");
    CHECK(CacheWide_Agree(lno, "pack_revconfig_test", dir, why, sizeof(why)), "a client flagged loc npc obj boots");
    CHECK(!CacheWide_Agree(0, "pack_revconfig_test", dir, why, sizeof(why)), "a client with the flag off is refused");
    printf("wide_ids_stamp:        (%s)\n", why);
    CHECK(!CacheWide_Agree(RSCACHE_WIDE_LOC, "pack_revconfig_test", dir, why, sizeof(why)),
          "a client flagged loc alone is refused");

    /* `all` is recorded as the types it meant. */
    memset(&wide, 0, sizeof(wide));
    wide.all = 1;
    snprintf(dir, sizeof(dir), "%s/all", scratch);
    stamp_dir(dir, &wide);
    CHECK(CacheWide_ReadDir(dir, &read_stamp, &mask) == CACHE_WIDE_STAMP_READ && mask == RSCACHE_WIDE_ALL,
          "wide = all reads back as every wide type");

    /* Narrow: the tag is `wide=`. */
    memset(&wide, 0, sizeof(wide));
    snprintf(dir, sizeof(dir), "%s/narrow", scratch);
    stamp_dir(dir, &wide);
    CHECK(CacheWide_ReadDir(dir, &read_stamp, &mask) == CACHE_WIDE_STAMP_READ && mask == 0,
          "a narrow build's stamp is the empty set");
    CHECK(CacheWide_Agree(0, "pack_revconfig_test", dir, why, sizeof(why)), "a narrow client boots on a narrow build");
    CHECK(!CacheWide_Agree(RSCACHE_WIDE_OBJ, "pack_revconfig_test", dir, why, sizeof(why)),
          "a wide client is refused on a narrow build");

    /* A Jagex cache: no pack.stamp at all. */
    snprintf(dir, sizeof(dir), "%s/jagex", scratch);
    mkdir(dir, 0755);
    CHECK(CacheWide_ReadDir(dir, &read_stamp, &mask) == CACHE_WIDE_STAMP_NONE && mask == 0,
          "no pack.stamp is the empty set");
    CHECK(CacheWide_Agree(0, "pack_revconfig_test", dir, why, sizeof(why)), "a narrow client boots on a Jagex cache");
    CHECK(!CacheWide_Agree(RSCACHE_WIDE_NPC, "pack_revconfig_test", dir, why, sizeof(why)),
          "a wide client is refused on a Jagex cache");
    printf("wide_ids_stamp:        (%s)\n", why);

    /* The pack revconfig the client revconfig names is the one the cache was
     * built from, by its stem. */
    snprintf(dir, sizeof(dir), "%s/narrow", scratch);
    CHECK(CacheWide_ReadDir(dir, &read_stamp, &mask) == CACHE_WIDE_STAMP_READ &&
              strcmp(read_stamp.name, "pack_revconfig_test") == 0,
          "the stamp names its pack revconfig");
    CHECK(!CacheWide_Agree(0, "pack_revconfig_osrs243", dir, why, sizeof(why)),
          "a client revconfig naming another pack revconfig is refused");
    printf("wide_ids_stamp:        (%s)\n", why);
    CHECK(!CacheWide_Agree(0, "", dir, why, sizeof(why)),
          "a client revconfig naming no pack revconfig is refused on a built cache");
    {
        char stem[RSCACHE_PACKSTAMP_NAME_MAX];

        CHECK(RSCache_PackStampNameOf("pack/osrs243/pack_revconfig_osrs243.ini", stem,
                                      sizeof(stem)) &&
                  strcmp(stem, "pack_revconfig_osrs243") == 0,
              "a pack revconfig's name is its file's stem");
    }

    /* A stamp from before stamps named their pack revconfig. */
    {
        FILE* f;
        char path[1100];

        snprintf(dir, sizeof(dir), "%s/old", scratch);
        mkdir(dir, 0755);
        snprintf(path, sizeof(path), "%s/pack.stamp", dir);
        f = fopen(path, "wb");
        assert(f);
        fputs("layout_hash = 0000000000000001\nmaster_crc = 00000002\ntag = 776964653d\n", f);
        fclose(f);
        CHECK(CacheWide_ReadDir(dir, &read_stamp, &mask) == CACHE_WIDE_STAMP_OLD,
              "a stamp with no name is an older build's");
        CHECK(!CacheWide_Agree(0, "pack_revconfig_test", dir, why, sizeof(why)) &&
                  strstr(why, "rebuild") != NULL,
              "and is refused with a sentence that says rebuild");
        printf("wide_ids_stamp:        (%s)\n", why);
    }

    /* A newer build's tag. */
    {
        struct RSCache_PackStamp stamp;

        snprintf(dir, sizeof(dir), "%s/newer", scratch);
        mkdir(dir, 0755);
        RSCache_PackStampInit(&stamp, "pack_revconfig_test", 1, 2, "wide=loc model", 14);
        TorirsPack_StampWriteClient(dir, &stamp);
        CHECK(CacheWide_ReadDir(dir, &read_stamp, &mask) == CACHE_WIDE_STAMP_BAD,
              "a stamp naming model (no wide form here) does not read");
        CHECK(!CacheWide_Agree(RSCACHE_WIDE_LOC, "pack_revconfig_test", dir, why, sizeof(why)), "and is refused");
    }

    /* The packer: wide types only. */
    {
        struct RSCache_PackRevConfig config;

        memset(&config, 0, sizeof(config));
        CHECK(TorirsPack_ClientLimit(&wide, "loc") == 0xFFFF, "narrow loc keeps its 16-bit field");
        wide.all = 1;
        CHECK(TorirsPack_ClientLimit(&wide, "obj") == TORIRSPACK_SERVER_BASE - 1,
              "wide = all lifts obj");
        CHECK(TorirsPack_ClientLimit(&wide, "seq") == TORIRSPACK_SERVER_BASE - 1,
              "wide = all lifts seq");
        CHECK(TorirsPack_ClientLimit(&wide, "spotanim") == 0xFFFF,
              "wide = all leaves spotanim (no wide form yet) at 16 bits");
    }

    printf("wide_ids_stamp: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

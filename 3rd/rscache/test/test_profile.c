/*
 * Cache-profile and identity-model tests.
 *
 * Regression cover for the ambiguity the profile layer removes: revision numbers
 * from independent lineages (dat1 RS2, dat2 RS2, OldSchool) must not be compared
 * across games, and client-build quirks must travel with a stated identity.
 */

#include "rscache_test.h"

#include <rscache.h>
#include <rscache_revs.h>

static void
test_profile_zero(void)
{
    RSCACHE_TEST_GROUP("ProfileZero is UNSET");

    struct RSCache cache = RSCache_ProfileZero();
    RSCACHE_CHECK_EQ(cache.game, RSCACHE_GAME_UNSET);
    RSCACHE_CHECK_EQ(cache.epoch, RSCACHE_EPOCH_UNSET);
    RSCACHE_CHECK_EQ(cache.revision, RSCACHE_REVISION_UNKNOWN);
    RSCACHE_CHECK_EQ(cache.quirks, 0u);
    RSCACHE_CHECK(!RSCache_ProfileIsIdentified(&cache));
    RSCACHE_CHECK(cache.rev == NULL);
    RSCACHE_CHECK(!RSCache_IsDat1(&cache));
    RSCACHE_CHECK(!RSCache_IsOsrs(&cache));
    RSCACHE_CHECK(!RSCache_IsRs2Dat2(&cache));
    RSCACHE_CHECK(!RSCache_HasQuirk(&cache, RSCACHE_QUIRK_KRONOS));

    RSCACHE_CHECK(!RSCache_IsDat1(NULL));
    RSCACHE_CHECK(!RSCache_HasQuirk(NULL, RSCACHE_QUIRK_KRONOS));
}

static void
test_named_profiles(void)
{
    RSCACHE_TEST_GROUP("named profile identity");

    struct RSCache cache;

    RSCACHE_CHECK(RSCache_ProfileByName("lc254", &cache));
    RSCACHE_CHECK_EQ(cache.game, RSCACHE_GAME_RS2);
    RSCACHE_CHECK_EQ(cache.epoch, RSCACHE_EPOCH_DAT1);
    RSCACHE_CHECK_EQ(cache.revision, 254);
    RSCACHE_CHECK_EQ(cache.quirks, 0u);
    RSCACHE_CHECK(RSCache_IsDat1(&cache));

    RSCACHE_CHECK(RSCache_ProfileByName("osrs230", &cache));
    RSCACHE_CHECK_EQ(cache.game, RSCACHE_GAME_OLDSCHOOL);
    RSCACHE_CHECK_EQ(cache.epoch, RSCACHE_EPOCH_DAT2);
    RSCACHE_CHECK_EQ(cache.revision, 230);
    RSCACHE_CHECK_EQ(cache.quirks, 0u);
    RSCACHE_CHECK(RSCache_IsOsrs(&cache));

    RSCACHE_CHECK(RSCache_ProfileByName("rs530", &cache));
    RSCACHE_CHECK_EQ(cache.game, RSCACHE_GAME_RS2);
    RSCACHE_CHECK_EQ(cache.epoch, RSCACHE_EPOCH_DAT2);
    RSCACHE_CHECK_EQ(cache.revision, 530);
    RSCACHE_CHECK_EQ(cache.quirks, 0u);
    RSCACHE_CHECK(RSCache_IsRs2Dat2(&cache));
    RSCACHE_CHECK(RSCache_ProfileRev(&cache)->anim.frame == &RSCACHE_FRAME_V1);
    RSCACHE_CHECK(RSCache_ProfileRev(&cache)->anim.framemap == &RSCACHE_FRAMEMAP_V3);
    RSCACHE_CHECK(RSCache_ProfileByName("530", &cache));
    RSCACHE_CHECK_EQ(cache.revision, 530);

    RSCACHE_CHECK(RSCache_ProfileByName("643", &cache));
    RSCACHE_CHECK_EQ(cache.game, RSCACHE_GAME_RS2);
    RSCACHE_CHECK_EQ(cache.epoch, RSCACHE_EPOCH_DAT2);
    RSCACHE_CHECK_EQ(cache.revision, 643);
    RSCACHE_CHECK_EQ(cache.quirks, 0u);
    RSCACHE_CHECK(RSCache_IsRs2Dat2(&cache));

    RSCACHE_CHECK(RSCache_ProfileByName("kronos", &cache));
    RSCACHE_CHECK_EQ(cache.game, RSCACHE_GAME_OLDSCHOOL);
    RSCACHE_CHECK_EQ(cache.epoch, RSCACHE_EPOCH_DAT2);
    RSCACHE_CHECK_EQ(cache.revision, 184);
    RSCACHE_CHECK(RSCache_HasQuirk(&cache, RSCACHE_QUIRK_KRONOS));

    RSCACHE_CHECK(!RSCache_ProfileByName("nope", &cache));
}

static void
test_profile_for_identity(void)
{
    RSCACHE_TEST_GROUP("ProfileForIdentity");

    /* Exact (game, epoch, revision) match. */
    struct RSCache cache = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 230, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK_EQ(cache.game, RSCACHE_GAME_OLDSCHOOL);
    RSCACHE_CHECK_EQ(cache.epoch, RSCACHE_EPOCH_DAT2);
    RSCACHE_CHECK_EQ(cache.revision, 230);
    RSCACHE_CHECK(cache.rev == &RSCACHE_REV_OSRS230);

    /* Caller-stated quirks are not overwritten by the registry row. */
    cache = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 184, RSCACHE_QUIRK_KRONOS);
    RSCACHE_CHECK(RSCache_HasQuirk(&cache, RSCACHE_QUIRK_KRONOS));

    /* No exact match: identity verbatim, no table. */
    cache = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 250, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK_EQ(cache.revision, 250);

    /* A listed identity reaches its revision table; an unlisted one has none. */
    RSCACHE_CHECK(cache.rev == NULL);
    cache = RSCache_ProfileForIdentity(RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 643, 0);
    RSCACHE_CHECK(cache.rev == &RSCACHE_REV_RS643);

    cache = RSCache_ProfileForIdentity(RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 727, 0);
    RSCACHE_CHECK(cache.rev == &RSCACHE_REV_RS727);

    /* The 530 row preserves its critical boundary: skeleton V3, frame V1. */
    cache = RSCache_ProfileForIdentity(RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 530, 0);
    RSCACHE_CHECK(cache.rev == &RSCACHE_REV_RS530);
    RSCACHE_CHECK(cache.rev->anim.framemap == &RSCACHE_FRAMEMAP_V3);
    RSCACHE_CHECK(cache.rev->anim.frame == &RSCACHE_FRAME_V1);
}

static void
test_name_parsers(void)
{
    RSCACHE_TEST_GROUP("identity name parsers");

    RSCACHE_CHECK_EQ(RSCache_GameFromName("oldschool"), RSCACHE_GAME_OLDSCHOOL);
    RSCACHE_CHECK_EQ(RSCache_GameFromName("rs2"), RSCACHE_GAME_RS2);
    RSCACHE_CHECK_EQ(RSCache_GameFromName("nope"), RSCACHE_GAME_UNSET);
    RSCACHE_CHECK_EQ(RSCache_GameFromName(NULL), RSCACHE_GAME_UNSET);
    RSCACHE_CHECK(strcmp(RSCache_GameName(RSCACHE_GAME_OLDSCHOOL), "oldschool") == 0);
    RSCACHE_CHECK(strcmp(RSCache_GameName(RSCACHE_GAME_RS2), "rs2") == 0);
    RSCACHE_CHECK(strcmp(RSCache_GameName(RSCACHE_GAME_UNSET), "unset") == 0);

    RSCACHE_CHECK_EQ(RSCache_EpochFromName("dat1"), RSCACHE_EPOCH_DAT1);
    RSCACHE_CHECK_EQ(RSCache_EpochFromName("dat2"), RSCACHE_EPOCH_DAT2);
    RSCACHE_CHECK_EQ(RSCache_EpochFromName("js5"), RSCACHE_EPOCH_UNSET);
    RSCACHE_CHECK(strcmp(RSCache_EpochName(RSCACHE_EPOCH_DAT1), "dat1") == 0);
    RSCACHE_CHECK(strcmp(RSCache_EpochName(RSCACHE_EPOCH_DAT2), "dat2") == 0);

    uint32_t quirks = 0;
    RSCACHE_CHECK(RSCache_QuirksFromList("none", &quirks));
    RSCACHE_CHECK_EQ(quirks, 0u);
    RSCACHE_CHECK(RSCache_QuirksFromList("kronos", &quirks));
    RSCACHE_CHECK_EQ(quirks, RSCACHE_QUIRK_KRONOS);
    RSCACHE_CHECK(RSCache_QuirksFromList("kronos,none", &quirks));
    RSCACHE_CHECK_EQ(quirks, RSCACHE_QUIRK_KRONOS);
    RSCACHE_CHECK(RSCache_QuirksFromList("void_rs634_no_xteas", &quirks));
    RSCACHE_CHECK_EQ(quirks, RSCACHE_QUIRK_VOID_RS634_NO_XTEAS);
    RSCACHE_CHECK(RSCache_QuirksFromList("kronos,void_rs634_no_xteas", &quirks));
    RSCACHE_CHECK_EQ(quirks, RSCACHE_QUIRK_KRONOS | RSCACHE_QUIRK_VOID_RS634_NO_XTEAS);
    RSCACHE_CHECK(!RSCache_QuirksFromList("wat", &quirks));

    char buf[64];
    RSCache_QuirksName(0, buf, sizeof(buf));
    RSCACHE_CHECK(strcmp(buf, "none") == 0);
    RSCache_QuirksName(RSCACHE_QUIRK_KRONOS, buf, sizeof(buf));
    RSCACHE_CHECK(strcmp(buf, "kronos") == 0);
    RSCache_QuirksName(RSCACHE_QUIRK_VOID_RS634_NO_XTEAS, buf, sizeof(buf));
    RSCACHE_CHECK(strcmp(buf, "void_rs634_no_xteas") == 0);
    RSCache_QuirksName(
        RSCACHE_QUIRK_KRONOS | RSCACHE_QUIRK_VOID_RS634_NO_XTEAS, buf, sizeof(buf));
    RSCACHE_CHECK(strcmp(buf, "kronos,void_rs634_no_xteas") == 0);
}

static void
test_map_locs_encrypted(void)
{
    RSCACHE_TEST_GROUP("MapLocsEncrypted");

    struct RSCache cache;

    RSCACHE_CHECK(RSCache_ProfileByName("osrs239", &cache));
    RSCACHE_CHECK(!RSCache_MapLocsEncrypted(&cache));

    RSCACHE_CHECK(RSCache_ProfileByName("osrs230", &cache));
    RSCACHE_CHECK(RSCache_MapLocsEncrypted(&cache));

    RSCACHE_CHECK(RSCache_ProfileByName("osrs233", &cache));
    RSCACHE_CHECK(RSCache_MapLocsEncrypted(&cache));

    /* RS2 dat2 encrypts from 414; 643 is past the gate. */
    RSCACHE_CHECK(RSCache_ProfileByName("643", &cache));
    RSCACHE_CHECK(RSCache_MapLocsEncrypted(&cache));

    /* The answer is the revision table's (misc.map_locs): an identity no
     * table lists has none to give. The earliest RS2 dat2 table is keyed. */
    RSCACHE_CHECK(RSCache_ProfileByName("rs530", &cache));
    RSCACHE_CHECK(RSCache_MapLocsEncrypted(&cache));

    RSCACHE_CHECK(RSCache_ProfileByName("kronos", &cache));
    RSCACHE_CHECK(RSCache_MapLocsEncrypted(&cache));

    /* Dat1 has no dat2 map table — not encrypted. */
    RSCACHE_CHECK(RSCache_ProfileByName("lc254", &cache));
    RSCACHE_CHECK(!RSCache_MapLocsEncrypted(&cache));

    /* Void 634 quirk forces plaintext even past the RS2 414 XTEA gate. */
    cache = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 634, RSCACHE_QUIRK_VOID_RS634_NO_XTEAS);
    RSCACHE_CHECK(!RSCache_MapLocsEncrypted(&cache));
    cache = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 634, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(RSCache_MapLocsEncrypted(&cache));
}

static void
test_loc_flags(void)
{
    RSCACHE_TEST_GROUP("loc flags via the profile's table");

    struct RSCache dat1 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT1, 254, RSCACHE_QUIRK_NONE);
    int flags = RSCache_Dat2ConfigLocFlags(&dat1);
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_DAT);
    RSCACHE_CHECK(!(flags & RSCACHE_CONFIG_LOC_DECODE_OSRS_220));

    struct RSCache osrs230 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 230, RSCACHE_QUIRK_NONE);
    flags = RSCache_Dat2ConfigLocFlags(&osrs230);
    RSCACHE_CHECK(!(flags & RSCACHE_CONFIG_LOC_DECODE_DAT));
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_OSRS_220);
    RSCACHE_CHECK(!(flags & RSCACHE_CONFIG_LOC_DECODE_KRONOS));

    struct RSCache kronos = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 184, RSCACHE_QUIRK_KRONOS);
    flags = RSCache_Dat2ConfigLocFlags(&kronos);
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_KRONOS);
    RSCACHE_CHECK(!(flags & RSCACHE_CONFIG_LOC_DECODE_OSRS_220));

    struct RSCache rs643 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 643, RSCACHE_QUIRK_NONE);
    flags = RSCache_Dat2ConfigLocFlags(&rs643);
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_RS2);
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_RS2_NESTED_MODELS);

    struct RSCache rs530 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 530, RSCACHE_QUIRK_NONE);
    flags = RSCache_Dat2ConfigLocFlags(&rs530);
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_RS2);
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_RS2_530);
    RSCACHE_CHECK(!(flags & RSCACHE_CONFIG_LOC_DECODE_RS2_NESTED_MODELS));

    struct RSCache rs727 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 727, RSCACHE_QUIRK_NONE);
    flags = RSCache_Dat2ConfigLocFlags(&rs727);
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_RS2);
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_RS2_NESTED_MODELS);
    RSCACHE_CHECK(flags & RSCACHE_CONFIG_LOC_DECODE_LARGE_MODEL_IDS);
}

static void
test_font_metrics_codec_version(void)
{
    RSCACHE_TEST_GROUP("font metrics codec version");

    struct RSCache rs643 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 643, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(
        RSCache_ProfileRev(&rs643)->gfx.font_metrics == &RSCACHE_FONT_METRICS_V2);

    struct RSCache rs634 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 634, RSCACHE_QUIRK_VOID_RS634_NO_XTEAS);
    RSCACHE_CHECK(
        RSCache_ProfileRev(&rs634)->gfx.font_metrics == &RSCACHE_FONT_METRICS_V2);

    struct RSCache osrs230 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 230, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(
        RSCache_ProfileRev(&osrs230)->gfx.font_metrics == &RSCACHE_FONT_METRICS_V1);

    struct RSCache osrs239 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 239, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(
        RSCache_ProfileRev(&osrs239)->gfx.font_metrics == &RSCACHE_FONT_METRICS_V1);

    struct RSCache kronos = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 184, RSCACHE_QUIRK_KRONOS);
    RSCACHE_CHECK(
        RSCache_ProfileRev(&kronos)->gfx.font_metrics == &RSCACHE_FONT_METRICS_V1);
}

static void
test_rs2_config_codec_boundaries(void)
{
    RSCACHE_TEST_GROUP("RS2 config form boundaries");

    struct RSCache rs530 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 530, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(RSCache_ProfileRev(&rs530)->seq.seq == &seq_rs2_v1);
    RSCACHE_CHECK(RSCache_ProfileRev(&rs530)->obj.obj == &obj_rs2_v1);

    /* The 634/727 A/B guard: neither revision may pick up the other's forms.
     * 634 has its own obj form; its sequence form is 727's, which is not
     * leakage: the payload-free flags 15/16/18 exist from 558 up and rs558
     * names the same form. */
    struct RSCache rs634 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 634, RSCACHE_QUIRK_VOID_RS634_NO_XTEAS);
    struct RSCache rs727 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 727, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(RSCache_ProfileRev(&rs634)->seq.seq == &seq_rs2_v2);
    RSCACHE_CHECK(RSCache_ProfileRev(&rs634)->obj.obj == &obj_rs2_v2);
    /* The build-670 varuint model ids are the thing that must NOT reach 634. */
    RSCACHE_CHECK(RSCache_ProfileRev(&rs634)->obj.obj != &obj_rs2_v3);
    RSCACHE_CHECK(
        !(RSCache_Dat2ConfigObjFlags(&rs634) & RSCACHE_CONFIG_OBJ_DECODE_RS2_BUILD670));
    RSCACHE_CHECK(RSCache_ProfileRev(&rs727)->seq.seq == &seq_rs2_v2);
    /* rs727's spotanim layout is its revision table's misc.spotanim slot
     * (spotanim_rs2_v1), pinned in test/test_spotanim_forms.c. */
    RSCACHE_CHECK(RSCache_ProfileRev(&rs727)->seq.bas == &bas_rs2_v2);
    RSCACHE_CHECK(RSCache_ProfileRev(&rs727)->obj.obj == &obj_rs2_v3);
}

int
main(void)
{
    printf("cache profile tests\n");
    test_profile_zero();
    test_named_profiles();
    test_profile_for_identity();
    test_name_parsers();
    test_map_locs_encrypted();
    test_loc_flags();
    test_font_metrics_codec_version();
    test_rs2_config_codec_boundaries();
    return rscache_test_report("profile");
}

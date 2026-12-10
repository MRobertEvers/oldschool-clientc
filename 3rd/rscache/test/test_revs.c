/*
 * Revision registry tests: every `struct RSCache_Rev` table is reachable by
 * name and by identity, and every revision profile points `rev` at its table.
 *
 * Needs no cache on disk, so it never skips.
 */

#include "rscache_test.h"

#include <rscache.h>

struct table_case
{
    const char* name;
    struct RSCache (*profile)(void);
    const struct RSCache_Rev* table;
};

static const struct table_case TABLES[] = {
    { "lc225", RSCache_ProfileDat1Lc225, &RSCACHE_REV_LC225 },
    { "lc245_2", RSCache_ProfileDat1Lc245_2, &RSCACHE_REV_LC245_2 },
    { "lc254", RSCache_ProfileDat1Lc254, &RSCACHE_REV_LC254 },
    { "lc289", RSCache_ProfileDat1Lc289, &RSCACHE_REV_LC289 },
    { "osrs184_kronos", RSCache_ProfileDat2Osrs184Kronos, &RSCACHE_REV_OSRS184_KRONOS },
    { "osrs230", RSCache_ProfileDat2Osrs230, &RSCACHE_REV_OSRS230 },
    { "osrs231", RSCache_ProfileDat2Osrs231, &RSCACHE_REV_OSRS231 },
    { "osrs232", RSCache_ProfileDat2Osrs232, &RSCACHE_REV_OSRS232 },
    { "osrs233", RSCache_ProfileDat2Osrs233, &RSCACHE_REV_OSRS233 },
    { "osrs234", RSCache_ProfileDat2Osrs234, &RSCACHE_REV_OSRS234 },
    { "osrs235", RSCache_ProfileDat2Osrs235, &RSCACHE_REV_OSRS235 },
    { "osrs236", RSCache_ProfileDat2Osrs236, &RSCACHE_REV_OSRS236 },
    { "osrs237", RSCache_ProfileDat2Osrs237, &RSCACHE_REV_OSRS237 },
    { "osrs238", RSCache_ProfileDat2Osrs238, &RSCACHE_REV_OSRS238 },
    { "osrs239", RSCache_ProfileDat2Osrs239, &RSCACHE_REV_OSRS239 },
    { "osrs241", RSCache_ProfileDat2Osrs241, &RSCACHE_REV_OSRS241 },
    { "osrs242", RSCache_ProfileDat2Osrs242, &RSCACHE_REV_OSRS242 },
    { "osrs243", RSCache_ProfileDat2Osrs243, &RSCACHE_REV_OSRS243 },
    { "rs530", RSCache_ProfileDat2Rs530, &RSCACHE_REV_RS530 },
    { "rs558", RSCache_ProfileDat2Rs558, &RSCACHE_REV_RS558 },
    { "rs634", RSCache_ProfileDat2Rs634, &RSCACHE_REV_RS634 },
    { "rs634_void", RSCache_ProfileDat2Void634, &RSCACHE_REV_RS634_VOID },
    { "rs643", RSCache_ProfileDat2Rs643, &RSCACHE_REV_RS643 },
    { "rs727", RSCache_ProfileDat2Rs727, &RSCACHE_REV_RS727 },
};

#define TABLE_COUNT ((int)(sizeof(TABLES) / sizeof(TABLES[0])))

static void
test_registry_lists_every_table(void)
{
    RSCACHE_TEST_GROUP("registry lists every table once");

    RSCACHE_CHECK_EQ(rscache_revs_count, TABLE_COUNT);
    for( int i = 0; i < TABLE_COUNT; i++ )
    {
        int seen = 0;
        for( int j = 0; j < rscache_revs_count; j++ )
        {
            if( rscache_revs[j] == TABLES[i].table )
                seen++;
        }
        RSCACHE_CHECK_EQ(seen, 1);
        RSCACHE_CHECK_STR_EQ(TABLES[i].table->name, TABLES[i].name);
    }
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        for( int j = i + 1; j < rscache_revs_count; j++ )
            RSCACHE_CHECK(strcmp(rscache_revs[i]->name, rscache_revs[j]->name) != 0);
    }
}

static void
test_by_name(void)
{
    RSCACHE_TEST_GROUP("RevByName");

    for( int i = 0; i < TABLE_COUNT; i++ )
        RSCACHE_CHECK(RSCache_RevByName(TABLES[i].name) == TABLES[i].table);

    /* The profile vocabulary resolves to the same tables. */
    static const struct
    {
        const char* alias;
        const struct RSCache_Rev* table;
    } aliases[] = {
        { "kronos", &RSCACHE_REV_OSRS184_KRONOS },
        { "osrs184", &RSCACHE_REV_OSRS184_KRONOS },
        { "530", &RSCACHE_REV_RS530 },
        { "558", &RSCACHE_REV_RS558 },
        { "634", &RSCACHE_REV_RS634 },
        { "void634", &RSCACHE_REV_RS634_VOID },
        { "643", &RSCACHE_REV_RS643 },
        { "727", &RSCACHE_REV_RS727 },
    };
    for( size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++ )
        RSCACHE_CHECK(RSCache_RevByName(aliases[i].alias) == aliases[i].table);

    /* Every name ProfileByName accepts has a table, and it is the profile's. */
    static const char* const profile_names[] = {
        "lc225", "lc254", "lc245_2", "lc289", "osrs184", "kronos", "osrs230",
        "osrs231", "osrs232", "osrs233", "osrs234", "osrs235", "osrs236", "osrs237",
        "osrs238", "osrs239", "osrs241", "osrs242", "osrs243", "530", "rs530",
        "558", "rs558", "634", "rs634", "void634", "643", "rs643", "727", "rs727",
    };
    for( size_t i = 0; i < sizeof(profile_names) / sizeof(profile_names[0]); i++ )
    {
        struct RSCache profile;
        RSCACHE_CHECK(RSCache_ProfileByName(profile_names[i], &profile));
        RSCACHE_CHECK(profile.rev != NULL);
        RSCACHE_CHECK(RSCache_RevByName(profile_names[i]) == profile.rev);
    }

    RSCACHE_CHECK(RSCache_RevByName("osrs999") == NULL);
    RSCACHE_CHECK(RSCache_RevByName("") == NULL);
    RSCACHE_CHECK(RSCache_RevByName("OSRS239") == NULL);
}

static void
test_by_identity(void)
{
    RSCACHE_TEST_GROUP("RevFor / RevForIdentity");

    for( int i = 0; i < TABLE_COUNT; i++ )
    {
        const struct RSCache_Rev* t = TABLES[i].table;
        RSCACHE_CHECK(RSCache_RevForIdentity(t->game, t->epoch, t->revision, t->quirks) == t);
        if( t->quirks == RSCACHE_QUIRK_NONE )
            RSCACHE_CHECK(RSCache_RevFor(t->game, t->epoch, t->revision) == t);
    }

    /* Quirk builds are not what a bare identity means. */
    RSCACHE_CHECK(
        RSCache_RevFor(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 184) == NULL);
    RSCACHE_CHECK(
        RSCache_RevFor(RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 634) == &RSCACHE_REV_RS634);

    /* Misses: unlisted revision, wrong lineage, wrong container, unknown. */
    RSCACHE_CHECK(RSCache_RevFor(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 240) == NULL);
    RSCACHE_CHECK(RSCache_RevFor(RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 239) == NULL);
    RSCACHE_CHECK(RSCache_RevFor(RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 254) == NULL);
    RSCACHE_CHECK(
        RSCache_RevFor(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, RSCACHE_REVISION_UNKNOWN) ==
        NULL);
    RSCACHE_CHECK(RSCache_RevFor(RSCACHE_GAME_UNSET, RSCACHE_EPOCH_UNSET, 0) == NULL);
}

static void
test_profiles_point_at_tables(void)
{
    RSCACHE_TEST_GROUP("profile functions set rev");

    for( int i = 0; i < TABLE_COUNT; i++ )
    {
        struct RSCache profile = TABLES[i].profile();
        const struct RSCache_Rev* t = TABLES[i].table;
        RSCACHE_CHECK(profile.rev == t);
        /* The table states the identity its profile does. */
        RSCACHE_CHECK_EQ(t->game, profile.game);
        RSCACHE_CHECK_EQ(t->epoch, profile.epoch);
        RSCACHE_CHECK_EQ(t->revision, profile.revision);
        RSCACHE_CHECK_EQ(t->quirks, profile.quirks);

        /* The same identity stated in full finds the same table. */
        struct RSCache stated = RSCache_ProfileForIdentity(
            profile.game, profile.epoch, profile.revision, profile.quirks);
        RSCACHE_CHECK(stated.rev == t);
    }

    struct RSCache zero = RSCache_ProfileZero();
    RSCACHE_CHECK(zero.rev == NULL);

    /* Unlisted identities: NULL, not refused (yet). */
    struct RSCache stock184 = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 184, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(stock184.rev == NULL);
    RSCACHE_CHECK_EQ(stock184.revision, 184);
    struct RSCache unlisted = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 240, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(unlisted.rev == NULL);
    struct RSCache unknown = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, RSCACHE_REVISION_UNKNOWN, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(unknown.rev == NULL);
}

int
main(void)
{
    printf("revision table tests\n");
    test_registry_lists_every_table();
    test_by_name();
    test_by_identity();
    test_profiles_point_at_tables();
    return rscache_test_report("revs");
}

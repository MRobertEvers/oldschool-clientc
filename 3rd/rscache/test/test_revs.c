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
    const struct RSCache_Rev* table;
};

static const struct table_case TABLES[] = {
    { "lc225", &RSCACHE_REV_LC225 },
    { "lc245_2", &RSCACHE_REV_LC245_2 },
    { "lc254", &RSCACHE_REV_LC254 },
    { "lc289", &RSCACHE_REV_LC289 },
    { "rs377", &RSCACHE_REV_RS377 },
    { "osrs184", &RSCACHE_REV_OSRS184 },
    { "osrs184_kronos", &RSCACHE_REV_OSRS184_KRONOS },
    { "osrs222", &RSCACHE_REV_OSRS222 },
    { "osrs223", &RSCACHE_REV_OSRS223 },
    { "osrs224", &RSCACHE_REV_OSRS224 },
    { "osrs225", &RSCACHE_REV_OSRS225 },
    { "osrs226", &RSCACHE_REV_OSRS226 },
    { "osrs227", &RSCACHE_REV_OSRS227 },
    { "osrs228", &RSCACHE_REV_OSRS228 },
    { "osrs229", &RSCACHE_REV_OSRS229 },
    { "osrs230", &RSCACHE_REV_OSRS230 },
    { "osrs231", &RSCACHE_REV_OSRS231 },
    { "osrs232", &RSCACHE_REV_OSRS232 },
    { "osrs233", &RSCACHE_REV_OSRS233 },
    { "osrs234", &RSCACHE_REV_OSRS234 },
    { "osrs235", &RSCACHE_REV_OSRS235 },
    { "osrs236", &RSCACHE_REV_OSRS236 },
    { "osrs237", &RSCACHE_REV_OSRS237 },
    { "osrs238", &RSCACHE_REV_OSRS238 },
    { "osrs239", &RSCACHE_REV_OSRS239 },
    { "osrs240", &RSCACHE_REV_OSRS240 },
    { "osrs241", &RSCACHE_REV_OSRS241 },
    { "osrs242", &RSCACHE_REV_OSRS242 },
    { "osrs243", &RSCACHE_REV_OSRS243 },
    { "rs530", &RSCACHE_REV_RS530 },
    { "rs558", &RSCACHE_REV_RS558 },
    { "rs634", &RSCACHE_REV_RS634 },
    { "rs634_void", &RSCACHE_REV_RS634_VOID },
    { "rs643", &RSCACHE_REV_RS643 },
    { "rs643_void", &RSCACHE_REV_RS643_VOID },
    { "rs727", &RSCACHE_REV_RS727 },
    { "osrs1", &RSCACHE_REV_OSRS1 },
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
        { "osrs184", &RSCACHE_REV_OSRS184 },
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
        "lc225", "lc254", "lc245_2", "lc289", "rs377", "osrs184", "osrs184_kronos",
        "kronos", "osrs222", "osrs223", "osrs224", "osrs225", "osrs226", "osrs227", "osrs228", "osrs229", "osrs230", "osrs231", "osrs232", "osrs233", "osrs234", "osrs235",
        "osrs236", "osrs237", "osrs238", "osrs239", "osrs240", "osrs241", "osrs242", "osrs243",
        "530", "rs530", "558", "rs558", "634", "rs634", "void634", "643", "rs643",
        "rs643_void", "727", "rs727", "osrs1",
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
        RSCache_RevFor(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 184) == &RSCACHE_REV_OSRS184);
    RSCACHE_CHECK(
        RSCache_RevFor(RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 643) == &RSCACHE_REV_RS643);
    RSCACHE_CHECK(
        RSCache_RevFor(RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 634) == &RSCACHE_REV_RS634);

    /* Misses: unlisted revision, wrong lineage, wrong container, unknown. */
    RSCACHE_CHECK(RSCache_RevFor(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 244) == NULL);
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
    RSCACHE_TEST_GROUP("ProfileFromRev / ProfileByName set rev");

    for( int i = 0; i < TABLE_COUNT; i++ )
    {
        const struct RSCache_Rev* t = TABLES[i].table;
        struct RSCache profile = RSCache_ProfileFromRev(t);
        RSCACHE_CHECK(profile.rev == t);
        struct RSCache named;
        RSCACHE_CHECK(RSCache_ProfileByName(TABLES[i].name, &named));
        RSCACHE_CHECK(named.rev == t);
        RSCACHE_CHECK_EQ(named.game, profile.game);
        RSCACHE_CHECK_EQ(named.epoch, profile.epoch);
        RSCACHE_CHECK_EQ(named.revision, profile.revision);
        RSCACHE_CHECK_EQ(named.quirks, profile.quirks);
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

    /* Unlisted identities: NULL -- a profile that cannot decode. */
    struct RSCache unlisted = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 244, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(unlisted.rev == NULL);
    struct RSCache unknown = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, RSCACHE_REVISION_UNKNOWN, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK(unknown.rev == NULL);
}

/*
 * The tables added for identities that were in use without one (stock osrs184,
 * rs377, rs643_void): every slot is what the pre-table derivation gave that
 * identity. Pinned here by value: before the legacy-profile bridges were
 * removed this group also compared each slot's public answer (flags, codec
 * version, model set and author, sound forms) with the bridge's for the same
 * identity with `rev` cleared, and they agreed. (The sequence and bas codec
 * ids the bridges answered -- seq v1 / bas u16 for osrs184, bas u16 for rs377,
 * seq rs2_727 / bas u16 for rs643_void -- are the seq / bas forms below.)
 */
struct new_table_pin
{
    const struct RSCache_Rev* table;
    int game;
    int epoch;
    int revision;
    uint32_t quirks;
    const struct RSCache_OpForm* obj;
    const struct RSCache_OpForm* obj_jag;
    const struct RSCache_OpForm* npc;
    const struct RSCache_OpForm* npc_jag;
    const struct RSCache_OpForm* loc;
    const struct RSCache_OpForm* seq;
    const struct RSCache_OpForm* seq_jag;
    const struct RSCache_OpForm* bas;
    const struct RSCache_SynthForm* synth;
    const struct RSCache_SynthPack* pack;
    const struct RSCache_SynthMixer* mixer;
    const struct RSCache_ModelSet* models;
    bool music;
};

static void
test_new_tables_pin_old_derivation(void)
{
    RSCACHE_TEST_GROUP("osrs184 / rs377 / rs643_void / osrs1 state the old derivation");

    const struct new_table_pin pins[] = {
        { &RSCACHE_REV_OSRS184, RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 184,
          RSCACHE_QUIRK_NONE, &obj_osrs_v1, NULL, &npc_osrs_v1, NULL,
          &loc_osrs_kronos_v1, &seq_osrs_v1, NULL, &bas_rs2_v1, &RSCACHE_SYNTH_V2,
          &RSCACHE_SYNTH_ARCHIVE_V1, &RSCACHE_SYNTH_MIX_V2, &RSCACHE_MODEL_SET_OSRS_OB2, true },
        { &RSCACHE_REV_RS377, RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT1, 377, RSCACHE_QUIRK_NONE,
          /* npc NULL: a dat1 revision has no dat2 npc records (N8). */
          &obj_osrs_v1, &obj_jag_v1, NULL, &npc_jag_v1, &loc_jag_v1,
          &seq_osrs_v3, &seq_jag_v1, &bas_rs2_v1, &RSCACHE_SYNTH_V2, &RSCACHE_SYNTH_BANK_V1,
          &RSCACHE_SYNTH_MIX_V2, &RSCACHE_MODEL_SET_RS2_DAT1_SNIFF, false },
        { &RSCACHE_REV_RS643_VOID, RSCACHE_GAME_RS2, RSCACHE_EPOCH_DAT2, 643,
          RSCACHE_QUIRK_VOID_RS634_NO_XTEAS, &obj_rs2_v2, NULL, &npc_rs2_v1,
          NULL, &loc_rs2_v2, &seq_rs2_v2, NULL, &bas_rs2_v1, &RSCACHE_SYNTH_V2,
          &RSCACHE_SYNTH_ARCHIVE_V1, &RSCACHE_SYNTH_MIX_V2, &RSCACHE_MODEL_SET_RS2_DAT2, true },
        /* osrs1: what the pre-table osrs1 profile pinned (sequence V1, locs
         * without the retain byte) and derived for everything else; its
         * launch component / clientscript / cs2 forms are pinned by
         * test_osrs1 against cache.osrs1. */
        { &RSCACHE_REV_OSRS1, RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 1,
          RSCACHE_QUIRK_NONE, &obj_osrs_v1, NULL, &npc_osrs_v1, NULL,
          &loc_osrs_kronos_v1, &seq_osrs_v1, NULL, &bas_rs2_v1, &RSCACHE_SYNTH_V2,
          &RSCACHE_SYNTH_ARCHIVE_V1, &RSCACHE_SYNTH_MIX_V2, &RSCACHE_MODEL_SET_OSRS_OB2, true },
    };

    for( size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++ )
    {
        const struct new_table_pin* p = &pins[i];
        const struct RSCache_Rev* t = p->table;
        printf("   %s\n", t->name);

        RSCACHE_CHECK_EQ(t->game, p->game);
        RSCACHE_CHECK_EQ(t->epoch, p->epoch);
        RSCACHE_CHECK_EQ(t->revision, p->revision);
        RSCACHE_CHECK_EQ(t->quirks, p->quirks);

        RSCACHE_CHECK(t->obj.obj == p->obj);
        RSCACHE_CHECK(t->obj.obj_jag == p->obj_jag);
        RSCACHE_CHECK(t->npc.npc == p->npc);
        RSCACHE_CHECK(t->npc.npc_jag == p->npc_jag);
        RSCACHE_CHECK(t->loc.loc == p->loc);
        RSCACHE_CHECK(t->seq.seq == p->seq);
        RSCACHE_CHECK(t->seq.seq_jag == p->seq_jag);
        RSCACHE_CHECK(t->seq.bas == p->bas);
        RSCACHE_CHECK(t->sound.synth == p->synth);
        RSCACHE_CHECK(t->sound.pack == p->pack);
        RSCACHE_CHECK(t->sound.mixer == p->mixer);
        RSCACHE_CHECK(t->model.models == p->models);
        RSCACHE_CHECK((t->music.track.form != NULL) == p->music);
        RSCACHE_CHECK((t->music.patch != NULL) == p->music);

        /* The identity, stated in full, reaches the table. */
        struct RSCache profile =
            RSCache_ProfileForIdentity(p->game, p->epoch, p->revision, p->quirks);
        RSCACHE_CHECK(profile.rev == t);
        if( profile.rev != t )
            continue;

        /* The public answers through the table. */
        RSCACHE_CHECK(RSCache_SoundSlotsFor(&profile) == &t->sound);
    }
}

/* Every table names a form for every gfx / anim slot: a NULL slot would make
 * the forwarding entry point assert on a listed profile. */
static void
test_gfx_anim_slots_complete(void)
{
    RSCACHE_TEST_GROUP("every table fills its gfx and anim slots");
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        const struct RSCache_Rev* t = rscache_revs[i];
        RSCACHE_CHECK(t->gfx.texture != NULL);
        RSCACHE_CHECK(t->gfx.proctex != NULL);
        RSCACHE_CHECK(t->gfx.materials != NULL);
        RSCACHE_CHECK(t->gfx.sprites != NULL);
        RSCACHE_CHECK(t->gfx.font_metrics != NULL);
        RSCACHE_CHECK(t->anim.frame != NULL);
        RSCACHE_CHECK(t->anim.framemap != NULL);
        /* Procedural textures are an RS2 dat2 system. */
        if( t->gfx.procedural )
            RSCACHE_CHECK(t->game == RSCACHE_GAME_RS2 && t->epoch == RSCACHE_EPOCH_DAT2);
    }
}

int
main(void)
{
    printf("revision table tests\n");
    test_registry_lists_every_table();
    test_by_name();
    test_by_identity();
    test_profiles_point_at_tables();
    test_new_tables_pin_old_derivation();
    test_gfx_anim_slots_complete();
    return rscache_test_report("revs");
}

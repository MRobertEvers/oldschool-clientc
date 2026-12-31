/*
 * Wide ids (docs/PACK_REVCONFIG.md, "Wide ids on the client"): the wide forms
 * of loc, npc, obj, seq, varp and varbit, and the profile that selects them.
 *
 *   - RSCache_WideParse / WideName / ProfileWiden / ProfileWide;
 *   - per type: a record holding ids above 65,535 decodes wide, encodes wide
 *     to the same bytes, and the same record is refused by the narrow form;
 *   - narrow unchanged: the plain osrs243 profile still names the Jagex forms
 *     and a narrow record round-trips to its own bytes.
 *
 * Needs no cache on disk, so it never skips.
 */

#include "rscache_test.h"

#include <rscache.h>
#include <stdio.h>
#include <string.h>

static struct RSCache
plain243(void)
{
    struct RSCache p;
    RSCACHE_CHECK(RSCache_ProfileByName("osrs243", &p));
    return p;
}

static struct RSCache
wide243(uint32_t mask)
{
    struct RSCache p = plain243();
    RSCACHE_CHECK(RSCache_ProfileWiden(&p, mask));
    return p;
}

static void
test_profile(void)
{
    RSCACHE_TEST_GROUP("profile");
    uint32_t mask = 99;
    char bad[16];
    char name[64];

    RSCACHE_CHECK(RSCache_WideParse("loc npc", &mask, bad, sizeof(bad)));
    RSCACHE_CHECK_EQ(mask, RSCACHE_WIDE_LOC | RSCACHE_WIDE_NPC);
    RSCACHE_CHECK(RSCache_WideParse("all", &mask, bad, sizeof(bad)));
    RSCACHE_CHECK_EQ(mask, RSCACHE_WIDE_ALL);
    RSCACHE_CHECK(RSCache_WideParse("", &mask, bad, sizeof(bad)));
    RSCACHE_CHECK_EQ(mask, 0);
    mask = 5;
    RSCACHE_CHECK(!RSCache_WideParse("loc model", &mask, bad, sizeof(bad)));
    RSCACHE_CHECK_STR_EQ(bad, "model");
    RSCACHE_CHECK_EQ(mask, 5);
    RSCACHE_CHECK(!RSCache_WideParse("npc loc", &mask, bad, sizeof(bad)));
    RSCACHE_CHECK_STR_EQ(bad, "loc");
    RSCACHE_CHECK(!RSCache_WideParse("loc loc", &mask, bad, sizeof(bad)));
    RSCACHE_CHECK_STR_EQ(bad, "loc");
    RSCACHE_CHECK(!RSCache_WideParse("all obj", &mask, bad, sizeof(bad)));
    RSCACHE_CHECK(RSCache_WideParse("all param", &mask, bad, sizeof(bad)));
    RSCACHE_CHECK_EQ(mask, RSCACHE_WIDE_ALL | RSCACHE_WIDE_PARAM);
    RSCache_WideName(RSCACHE_WIDE_OBJ | RSCACHE_WIDE_LOC, name, sizeof(name));
    RSCACHE_CHECK_STR_EQ(name, "loc obj");
    RSCache_WideName(0, name, sizeof(name));
    RSCACHE_CHECK_STR_EQ(name, "");

    struct RSCache p = plain243();
    RSCACHE_CHECK(p.rev == &RSCACHE_REV_OSRS243);
    RSCACHE_CHECK_EQ(RSCache_ProfileWide(&p), 0);
    RSCACHE_CHECK(RSCache_ProfileWiden(&p, 0));
    RSCACHE_CHECK(p.rev == &RSCACHE_REV_OSRS243);
    RSCACHE_CHECK(p.rev->loc.loc == &loc_osrs_v4);

    /* A set with no derived revision is refused: only the sets a table names
     * exist (loc npc obj; param for the server's bodies). */
    RSCACHE_CHECK(!RSCache_ProfileWiden(&p, RSCACHE_WIDE_LOC | RSCACHE_WIDE_OBJ));
    RSCACHE_CHECK(p.rev == &RSCACHE_REV_OSRS243);
    RSCACHE_CHECK(!RSCache_ProfileWiden(&p, RSCACHE_WIDE_NPC));
    RSCACHE_CHECK(RSCache_ProfileWiden(&p, RSCACHE_WIDE_ALL));
    RSCACHE_CHECK_EQ(RSCache_ProfileWide(&p), RSCACHE_WIDE_ALL);
    RSCACHE_CHECK(p.rev->loc.loc == &loc_osrs_wide_v3);
    RSCACHE_CHECK(p.rev->npc.npc == &npc_osrs_wide_v3);
    RSCACHE_CHECK(p.rev->obj.obj == &obj_osrs_wide_v3);
    /* Identity unchanged: RSCache_ProfileRev accepts it. */
    RSCACHE_CHECK(RSCache_ProfileRev(&p) == p.rev);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigLocFlags(&p) & RSCACHE_CONFIG_LOC_DECODE_WIDE_LOC_IDS,
                     RSCACHE_CONFIG_LOC_DECODE_WIDE_LOC_IDS);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigObjFlags(&p) & RSCACHE_CONFIG_OBJ_DECODE_WIDE_OBJ_IDS,
                     RSCACHE_CONFIG_OBJ_DECODE_WIDE_OBJ_IDS);
    /* Re-widening starts from the plain table. */
    RSCACHE_CHECK(RSCache_ProfileWiden(&p, RSCACHE_WIDE_PARAM));
    RSCACHE_CHECK_EQ(RSCache_ProfileWide(&p), RSCACHE_WIDE_PARAM);
    RSCACHE_CHECK(p.rev->loc.loc == &loc_osrs_param_v1);
    RSCACHE_CHECK(RSCache_ProfileWiden(&p, 0));
    RSCACHE_CHECK(p.rev == &RSCACHE_REV_OSRS243);

    /* Only osrs243 has wide forms; Jagex tables are never widened. */
    struct RSCache old;
    RSCACHE_CHECK(RSCache_ProfileByName("osrs242", &old));
    RSCACHE_CHECK(!RSCache_ProfileWiden(&old, RSCACHE_WIDE_ALL));
    RSCACHE_CHECK(old.rev == &RSCACHE_REV_OSRS242);
    RSCACHE_CHECK(RSCache_ProfileWiden(&old, 0));
    RSCACHE_CHECK(!RSCache_ProfileWiden(&p, 0x40));
    for( int i = 0; i < RSCACHE_REV_OSRS243_DERIVED_COUNT; i++ )
        RSCACHE_CHECK(RSCache_OpFormVerify(RSCACHE_REV_OSRS243_DERIVED[i].loc.loc));
}

/* Big-endian helpers for hand-made records. */
static int
put2(uint8_t* b, int at, int v)
{
    b[at] = (uint8_t)(v >> 8);
    b[at + 1] = (uint8_t)v;
    return at + 2;
}

static int
put4(uint8_t* b, int at, int v)
{
    b[at] = (uint8_t)((uint32_t)v >> 24);
    b[at + 1] = (uint8_t)((uint32_t)v >> 16);
    b[at + 2] = (uint8_t)((uint32_t)v >> 8);
    b[at + 3] = (uint8_t)v;
    return at + 4;
}

static void
test_loc(void)
{
    RSCACHE_TEST_GROUP("loc");
    struct RSCache wide = wide243(RSCACHE_WIDE_ALL);
    struct RSCache narrow = plain243();
    uint8_t in[64];
    uint8_t out[256];
    int n = 0;

    /* 98: varbit 1, varp none, default 70000, two listed: 70001, 0x7000000.
     * The varbit and varp are four bytes too (varp and varbit are in the set). */
    in[n++] = 98;
    n = put4(in, n, 1);
    n = put4(in, n, -1);
    n = put4(in, n, 70000);
    in[n++] = 1;
    n = put4(in, n, 70001);
    n = put4(in, n, 0x7000000);
    in[n++] = 0;

    struct RSCache_Dat2ConfigLoc* loc = RSCache_Dat2ConfigLocNewDecodeProfile(&wide, (char*)in, n);
    RSCACHE_CHECK(loc != NULL);
    RSCACHE_CHECK_EQ(loc->transform_count, 3);
    RSCACHE_CHECK_EQ(loc->transforms[0], 70001);
    RSCACHE_CHECK_EQ(loc->transforms[1], 0x7000000);
    RSCACHE_CHECK_EQ(loc->transforms[2], 70000);
    RSCACHE_CHECK_EQ(loc->transform_varbit, 1);
    RSCACHE_CHECK_EQ(loc->transform_varp, -1);

    uint32_t w = RSCache_Dat2ConfigLocEncode(&wide, loc, out, sizeof(out));
    RSCACHE_CHECK_EQ(w, n);
    RSCACHE_CHECK(RSCache_Dat2ConfigLocEncodeBound(loc) >= w);
    RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
    /* The narrow (Jagex 242+) form's three-byte ids cannot hold 0x7000000. */
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigLocEncode(&narrow, loc, out, sizeof(out)), 0);

    /* A none in the list survives wide (-1 is 0xFFFFFFFF). */
    loc->transforms[0] = -1;
    w = RSCache_Dat2ConfigLocEncode(&wide, loc, out, sizeof(out));
    struct RSCache_Dat2ConfigLoc* back = RSCache_Dat2ConfigLocNewDecodeProfile(&wide, (char*)out, (int)w);
    RSCACHE_CHECK_EQ(back->transforms[0], -1);
    RSCACHE_CHECK_EQ(back->transforms[1], 0x7000000);
    RSCache_Dat2ConfigLocFree(back);
    RSCache_Dat2ConfigLocFree(loc);

    /* Narrow unchanged: Jagex's 98 with u24 ids round-trips under osrs243. */
    n = 0;
    in[n++] = 98;
    n = put2(in, n, 1);
    n = put2(in, n, 0xFFFF);
    in[n++] = 0x01, in[n++] = 0x11, in[n++] = 0x70; /* 70000 */
    in[n++] = 0;
    in[n++] = 0xFF, in[n++] = 0xFF, in[n++] = 0xFF; /* none */
    in[n++] = 0;
    loc = RSCache_Dat2ConfigLocNewDecodeProfile(&narrow, (char*)in, n);
    RSCACHE_CHECK_EQ(loc->transforms[0], -1);
    RSCACHE_CHECK_EQ(loc->transforms[1], 70000);
    w = RSCache_Dat2ConfigLocEncode(&narrow, loc, out, sizeof(out));
    RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
    RSCache_Dat2ConfigLocFree(loc);
}

static void
test_npc(void)
{
    RSCACHE_TEST_GROUP("npc");
    struct RSCache wide = wide243(RSCACHE_WIDE_ALL);
    struct RSCache narrow = plain243();
    uint8_t in[64];
    uint8_t out[512];
    int n = 0;

    /* 118: varbit 2, varp none, default 70000, two listed: 70001, none. The
     * varbit and varp are four bytes too. */
    in[n++] = 118;
    n = put4(in, n, 2);
    n = put4(in, n, -1);
    n = put4(in, n, 70000);
    in[n++] = 1;
    n = put4(in, n, 70001);
    n = put4(in, n, -1);
    in[n++] = 0;

    struct RSCache_Dat2ConfigNpc* npc = RSCache_Dat2ConfigNpcNewDecodeProfile(&wide, (char*)in, n);
    RSCACHE_CHECK(npc != NULL);
    RSCACHE_CHECK_EQ(npc->configs_count, 3);
    RSCACHE_CHECK_EQ(npc->configs[0], 70001);
    RSCACHE_CHECK_EQ(npc->configs[1], -1);
    RSCACHE_CHECK_EQ(npc->configs[2], 70000);
    RSCACHE_CHECK_EQ(npc->varbit_id, 2);
    uint32_t w = RSCache_Dat2ConfigNpcEncodeProfile(&wide, npc, out, sizeof(out));
    RSCACHE_CHECK_EQ(w, n);
    RSCACHE_CHECK(RSCache_Dat2ConfigNpcEncodeBound(npc) >= w);
    RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigNpcEncodeProfile(&narrow, npc, out, sizeof(out)), 0);
    RSCache_Dat2ConfigNpcFree(npc);

    /* Narrow unchanged. */
    n = 0;
    in[n++] = 106;
    n = put2(in, n, 2);
    n = put2(in, n, 0xFFFF);
    in[n++] = 1;
    n = put2(in, n, 7);
    n = put2(in, n, 0xFFFF);
    in[n++] = 0;
    npc = RSCache_Dat2ConfigNpcNewDecodeProfile(&narrow, (char*)in, n);
    RSCACHE_CHECK_EQ(npc->configs[0], 7);
    RSCACHE_CHECK_EQ(npc->configs[1], -1);
    w = RSCache_Dat2ConfigNpcEncodeProfile(&narrow, npc, out, sizeof(out));
    RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
    RSCache_Dat2ConfigNpcFree(npc);
}

static void
test_obj(void)
{
    RSCACHE_TEST_GROUP("obj");
    struct RSCache wide = wide243(RSCACHE_WIDE_ALL);
    struct RSCache narrow = plain243();
    uint8_t in[64];
    uint8_t out[512];
    int n = 0;

    in[n++] = 97;
    n = put4(in, n, 70000);
    in[n++] = 98;
    n = put4(in, n, 70001);
    in[n++] = 100;
    n = put4(in, n, 70002);
    n = put2(in, n, 5);
    in[n++] = 139;
    n = put4(in, n, 70005);
    in[n++] = 140;
    n = put4(in, n, 70006);
    in[n++] = 148;
    n = put4(in, n, 70003);
    in[n++] = 149;
    n = put4(in, n, 70004);
    in[n++] = 0;

    struct RSCache_Dat2ConfigObj* obj = RSCache_Dat2ConfigObjNewDecodeProfile(&wide, (char*)in, n);
    RSCACHE_CHECK(obj != NULL);
    RSCACHE_CHECK_EQ(obj->noted_id, 70000);
    RSCACHE_CHECK_EQ(obj->noted_template, 70001);
    RSCACHE_CHECK_EQ(obj->count_obj[0], 70002);
    RSCACHE_CHECK_EQ(obj->count_co[0], 5);
    RSCACHE_CHECK_EQ(obj->placeholder_id, 70003);
    RSCACHE_CHECK_EQ(obj->placeholder_template_id, 70004);
    RSCACHE_CHECK_EQ(obj->bought_id, 70005);
    RSCACHE_CHECK_EQ(obj->bought_template_id, 70006);
    uint32_t w = RSCache_Dat2ConfigObjEncodeProfile(&wide, obj, out, sizeof(out));
    RSCACHE_CHECK_EQ(w, n);
    RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigObjEncodeProfile(&narrow, obj, out, sizeof(out)), 0);
    RSCache_Dat2ConfigObjFree(obj);

    /* Narrow unchanged. */
    n = 0;
    in[n++] = 97;
    n = put2(in, n, 1000);
    in[n++] = 100;
    n = put2(in, n, 1001);
    n = put2(in, n, 5);
    in[n++] = 0;
    obj = RSCache_Dat2ConfigObjNewDecodeProfile(&narrow, (char*)in, n);
    RSCACHE_CHECK_EQ(obj->noted_id, 1000);
    RSCACHE_CHECK_EQ(obj->count_obj[0], 1001);
    w = RSCache_Dat2ConfigObjEncodeProfile(&narrow, obj, out, sizeof(out));
    RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
    RSCache_Dat2ConfigObjFree(obj);
}

/* A wide set is a revision: osrs243_<set>, picked by name like any other. */
static void
test_derived_revisions(void)
{
    static const struct
    {
        const char* name;
        uint32_t mask;
    } k_sets[] = {
        { "osrs243_loc_npc_obj_seq_varp_varbit", RSCACHE_WIDE_ALL },
        { "osrs243_param", RSCACHE_WIDE_PARAM },
        { "osrs243_loc_npc_obj_seq_varp_varbit_param", RSCACHE_WIDE_ALL | RSCACHE_WIDE_PARAM },
    };
    struct RSCache p;

    printf("-- derived revisions\n");
    for( size_t i = 0; i < sizeof(k_sets) / sizeof(k_sets[0]); i++ )
    {
        RSCACHE_CHECK(RSCache_ProfileByName(k_sets[i].name, &p));
        RSCACHE_CHECK(RSCache_ProfileWide(&p) == k_sets[i].mask);
        RSCACHE_CHECK(RSCache_RevDerived(&RSCACHE_REV_OSRS243, k_sets[i].mask) == p.rev);
        RSCACHE_CHECK(strcmp(p.rev->name, k_sets[i].name) == 0);
        /* The identity stays osrs243's: an identity finds the base. */
        RSCACHE_CHECK(p.revision == 243);
        RSCACHE_CHECK(RSCache_RevForIdentity(p.game, p.epoch, p.revision, p.quirks) ==
                      &RSCACHE_REV_OSRS243);
        /* A derived revision's base is osrs243. */
        RSCACHE_CHECK(RSCache_RevDerived(p.rev, 0) == &RSCACHE_REV_OSRS243);
    }
    RSCACHE_CHECK(RSCache_RevDerived(&RSCACHE_REV_OSRS243, 0) == &RSCACHE_REV_OSRS243);
    RSCACHE_CHECK(RSCache_RevDerived(RSCache_RevByName("osrs239"), RSCACHE_WIDE_ALL) == NULL);
    /* The partial sets and the old numeric spelling are gone. */
    for( uint32_t m = 1; m < 7; m++ )
        RSCACHE_CHECK(RSCache_RevDerived(&RSCACHE_REV_OSRS243, m) == NULL);
    RSCACHE_CHECK(RSCache_RevDerivedClient(&RSCACHE_REV_OSRS243, RSCACHE_WIDE_ALL) ==
                  RSCache_RevByName("osrs243_loc_npc_obj_seq_varp_varbit"));
    RSCACHE_CHECK(RSCache_RevDerivedClient(&RSCACHE_REV_OSRS243, RSCACHE_WIDE_PARAM) == NULL);
    RSCACHE_CHECK(RSCache_RevDerivedClient(&RSCACHE_REV_OSRS243, RSCACHE_WIDE_LOC) == NULL);
    RSCACHE_CHECK(RSCache_RevDerivedClient(&RSCACHE_REV_OSRS243, 0) == &RSCACHE_REV_OSRS243);
    RSCACHE_CHECK(!RSCache_ProfileByName("osrs243_7", &p));
    RSCACHE_CHECK(!RSCache_ProfileByName("osrs243_1", &p));
}

/* One 249 entry: an int param `key` = `value`, then the terminator. `key_bytes`
 * is the form's key width. Returns the length. */
static int
params_record(
    uint8_t* b,
    int key_bytes,
    int key,
    int value)
{
    int n = 0;

    b[n++] = 249;
    b[n++] = 1;
    b[n++] = RSCACHE_PARAM_INT;
    if( key_bytes == 4 )
        n = put4(b, n, key);
    else
    {
        b[n++] = (uint8_t)(key >> 16);
        b[n++] = (uint8_t)(key >> 8);
        b[n++] = (uint8_t)key;
    }
    n = put4(b, n, value);
    b[n++] = 0;
    return n;
}

/* `param` (RSCACHE_WIDE_PARAM): the width of opcode 249's key is the form's.
 * A key past 24 bits round-trips through the param forms of all three types;
 * the narrow forms refuse it (Encode 0, not an abort); a narrow record is one
 * byte longer per entry in the param form and otherwise the same. */
static void
test_param(void)
{
    RSCACHE_TEST_GROUP("param");
    const uint32_t sets[2] = { RSCACHE_WIDE_PARAM, RSCACHE_WIDE_ALL | RSCACHE_WIDE_PARAM };
    struct RSCache narrow = plain243();
    uint8_t in[64];
    uint8_t out[256];
    uint8_t small[64];
    int n;
    int small_n;
    uint32_t w;

    RSCACHE_CHECK_EQ(RSCache_WideTypeBit("param", 5), RSCACHE_WIDE_PARAM);
    {
        uint32_t mask = 0;
        char bad[16];

        RSCACHE_CHECK(RSCache_WideParse("all", &mask, bad, sizeof(bad)));
        RSCACHE_CHECK_EQ(mask, RSCACHE_WIDE_ALL);
        RSCACHE_CHECK(!(mask & RSCACHE_WIDE_PARAM));
        RSCACHE_CHECK(
            RSCache_WideParse("loc npc obj seq varp varbit param", &mask, bad, sizeof(bad)));
        RSCACHE_CHECK_EQ(mask, RSCACHE_WIDE_ALL | RSCACHE_WIDE_PARAM);
    }
    /* Only the sets a client can take have a param table. */
    RSCACHE_CHECK(RSCache_RevDerived(&RSCACHE_REV_OSRS243, RSCACHE_WIDE_LOC | RSCACHE_WIDE_PARAM) ==
                  NULL);
    RSCACHE_CHECK(RSCache_RevDerived(&RSCACHE_REV_OSRS243, RSCACHE_WIDE_PARAM) ==
                  &RSCACHE_REV_OSRS243_DERIVED[1]);
    RSCACHE_CHECK(RSCache_RevDerived(&RSCACHE_REV_OSRS243, RSCACHE_WIDE_ALL | RSCACHE_WIDE_PARAM) ==
                  &RSCACHE_REV_OSRS243_DERIVED[2]);

    n = params_record(in, 4, 0x01000001, 77);
    small_n = params_record(small, 3, 5, 77);
    for( int s = 0; s < 2; s++ )
    {
        struct RSCache wide = wide243(sets[s]);
        char name[64];

        RSCACHE_CHECK_EQ(RSCache_ProfileWide(&wide), sets[s]);
        snprintf(name, sizeof(name), "%s", wide.rev->name);
        {
            struct RSCache by_name;

            RSCACHE_CHECK(RSCache_ProfileByName(name, &by_name));
            RSCACHE_CHECK(by_name.rev == wide.rev);
        }
        RSCACHE_CHECK(RSCache_OpFormVerify(wide.rev->obj.obj));
        RSCACHE_CHECK(RSCache_OpFormVerify(wide.rev->npc.npc));
        RSCACHE_CHECK(RSCache_OpFormVerify(wide.rev->loc.loc));

        struct RSCache_Dat2ConfigObj* obj = RSCache_Dat2ConfigObjNewDecodeProfile(&wide, (char*)in, n);
        RSCACHE_CHECK(obj != NULL);
        RSCACHE_CHECK_EQ(obj->params.count, 1);
        RSCACHE_CHECK_EQ(obj->params.keys[0], 0x01000001);
        w = RSCache_Dat2ConfigObjEncodeProfile(&wide, obj, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigObjEncodeProfile(&narrow, obj, out, sizeof(out)), 0);
        RSCache_Dat2ConfigObjFree(obj);

        struct RSCache_Dat2ConfigNpc* npc = RSCache_Dat2ConfigNpcNewDecodeProfile(&wide, (char*)in, n);
        RSCACHE_CHECK(npc != NULL);
        RSCACHE_CHECK_EQ(npc->params.keys[0], 0x01000001);
        w = RSCache_Dat2ConfigNpcEncodeProfile(&wide, npc, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigNpcEncodeProfile(&narrow, npc, out, sizeof(out)), 0);
        RSCache_Dat2ConfigNpcFree(npc);

        struct RSCache_Dat2ConfigLoc* loc = RSCache_Dat2ConfigLocNewDecodeProfile(&wide, (char*)in, n);
        RSCACHE_CHECK(loc != NULL);
        RSCACHE_CHECK_EQ(loc->params.keys[0], 0x01000001);
        w = RSCache_Dat2ConfigLocEncode(&wide, loc, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigLocEncode(&narrow, loc, out, sizeof(out)), 0);
        RSCache_Dat2ConfigLocFree(loc);

        /* A narrow record re-encoded in the param form: one byte per key more,
         * the same key and value. */
        obj = RSCache_Dat2ConfigObjNewDecodeProfile(&narrow, (char*)small, small_n);
        RSCACHE_CHECK(obj != NULL);
        w = RSCache_Dat2ConfigObjEncodeProfile(&wide, obj, out, sizeof(out));
        RSCACHE_CHECK_EQ(w, (uint32_t)small_n + 1u);
        RSCACHE_CHECK(out[3] == 0 && out[4] == 0 && out[5] == 0 && out[6] == 5);
        RSCache_Dat2ConfigObjFree(obj);
    }

    /* Struct and inv, through their profile entry points: the same 249 map
     * (in[] without its terminator is one opcode; inv adds a size). */
    for( int s = 0; s < 2; s++ )
    {
        struct RSCache wide = wide243(sets[s]);
        struct RSCache_Dat2ConfigStruct st;
        struct RSCache_Dat2ConfigInv inv;
        uint8_t inv_in[64];
        int inv_n = 0;

        memset(&st, 0, sizeof(st));
        RSCache_Dat2ConfigStructDecodeProfile(&wide, &st, in, n);
        RSCACHE_CHECK_EQ(st.params.count, 1);
        RSCACHE_CHECK_EQ(st.params.keys[0], 0x01000001);
        w = RSCache_Dat2ConfigStructEncodeProfile(&wide, &st, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigStructEncodeBoundProfile(&wide, &st), (uint32_t)n);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigStructEncodeProfile(&narrow, &st, out, sizeof(out)), 0);
        RSCache_Dat2ConfigStructFreeInplace(&st);

        inv_in[inv_n++] = 2;
        inv_in[inv_n++] = 0;
        inv_in[inv_n++] = 28;
        memcpy(inv_in + inv_n, in, (size_t)n);
        inv_n += n;
        memset(&inv, 0, sizeof(inv));
        RSCache_Dat2ConfigInvDecodeProfile(&wide, &inv, inv_in, inv_n);
        RSCACHE_CHECK_EQ(inv.size, 28);
        RSCACHE_CHECK_EQ(inv.params.keys[0], 0x01000001);
        RSCACHE_CHECK_EQ(inv._consumed, inv_n);
        w = RSCache_Dat2ConfigInvEncodeProfile(&wide, &inv, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)inv_n && memcmp(inv_in, out, (size_t)inv_n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigInvEncodeBoundProfile(&wide, &inv), (uint32_t)inv_n);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigInvEncodeProfile(&narrow, &inv, out, sizeof(out)), 0);
        RSCache_Dat2ConfigInvFreeInplace(&inv);
    }
    /* Narrow: the profile entry points write what the old ones write. */
    {
        struct RSCache_Dat2ConfigStruct st;
        uint8_t legacy[64];

        memset(&st, 0, sizeof(st));
        RSCache_Dat2ConfigStructDecodeProfile(&narrow, &st, small, small_n);
        RSCACHE_CHECK_EQ(st.params.keys[0], 5);
        w = RSCache_Dat2ConfigStructEncodeProfile(&narrow, &st, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)small_n && memcmp(small, out, (size_t)small_n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigStructEncode(&st, legacy, sizeof(legacy)), w);
        RSCACHE_CHECK(memcmp(legacy, out, w) == 0);
        RSCache_Dat2ConfigStructFreeInplace(&st);
    }

    /* Narrow unchanged: osrs243's forms keep 3-byte keys. */
    {
        struct RSCache_Dat2ConfigObj* obj =
            RSCache_Dat2ConfigObjNewDecodeProfile(&narrow, (char*)small, small_n);

        RSCACHE_CHECK(obj != NULL);
        RSCACHE_CHECK_EQ(obj->params.keys[0], 5);
        w = RSCache_Dat2ConfigObjEncodeProfile(&narrow, obj, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)small_n && memcmp(small, out, (size_t)small_n) == 0);
        RSCache_Dat2ConfigObjFree(obj);
    }
}

/* `seq`: an animation id past 65,535 round-trips through every wide form that
 * names one (loc 24/106, npc 13-17/114-117, obj 161, spotanim 2), and the
 * narrow forms refuse it (Encode 0). */
static void
test_seq(void)
{
    RSCACHE_TEST_GROUP("seq");
    struct RSCache wide = wide243(RSCACHE_WIDE_ALL);
    struct RSCache narrow = plain243();
    uint8_t in[128];
    uint8_t out[512];
    int n = 0;
    uint32_t w;

    /* loc: 24 anim 70000, 106 two random anims (70001 delay 3, none delay 0). */
    in[n++] = 24;
    n = put4(in, n, 70000);
    in[n++] = 106;
    in[n++] = 2;
    n = put4(in, n, 70001);
    in[n++] = 3;
    n = put4(in, n, -1);
    in[n++] = 0;
    in[n++] = 0;
    {
        struct RSCache_Dat2ConfigLoc* loc =
            RSCache_Dat2ConfigLocNewDecodeProfile(&wide, (char*)in, n);

        RSCACHE_CHECK(loc != NULL);
        RSCACHE_CHECK_EQ(loc->seq_id, 70000);
        RSCACHE_CHECK_EQ(loc->random_seq_id_count, 2);
        RSCACHE_CHECK_EQ(loc->random_seq_ids[0], 70001);
        RSCACHE_CHECK_EQ(loc->random_seq_ids[1], -1);
        w = RSCache_Dat2ConfigLocEncode(&wide, loc, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigLocEncode(&narrow, loc, out, sizeof(out)), 0);
        RSCache_Dat2ConfigLocFree(loc);
    }

    /* npc: 13 ready 70000, 17 walk + turns, 115 run + turns, 116 crawl. */
    n = 0;
    in[n++] = 13;
    n = put4(in, n, 70000);
    in[n++] = 17;
    n = put4(in, n, 70001);
    n = put4(in, n, 70002);
    n = put4(in, n, 70003);
    n = put4(in, n, -1);
    in[n++] = 116;
    n = put4(in, n, 70004);
    in[n++] = 0;
    {
        struct RSCache_Dat2ConfigNpc* npc =
            RSCache_Dat2ConfigNpcNewDecodeProfile(&wide, (char*)in, n);

        RSCACHE_CHECK(npc != NULL);
        RSCACHE_CHECK_EQ(npc->standing_animation, 70000);
        RSCACHE_CHECK_EQ(npc->walking_animation, 70001);
        RSCACHE_CHECK_EQ(npc->rotate_right_animation, -1);
        RSCACHE_CHECK_EQ(npc->crawl_animation, 70004);
        w = RSCache_Dat2ConfigNpcEncodeProfile(&wide, npc, out, sizeof(out));
        RSCACHE_CHECK_EQ(w, (uint32_t)n);
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigNpcEncodeProfile(&narrow, npc, out, sizeof(out)), 0);
        RSCache_Dat2ConfigNpcFree(npc);
    }

    /* A narrow npc's 65535 (none) is -1 written wide: none stays none. */
    n = 0;
    in[n++] = 13;
    in[n++] = 0xFF;
    in[n++] = 0xFF;
    in[n++] = 0;
    {
        struct RSCache_Dat2ConfigNpc* npc =
            RSCache_Dat2ConfigNpcNewDecodeProfile(&narrow, (char*)in, n);

        RSCACHE_CHECK(npc != NULL);
        w = RSCache_Dat2ConfigNpcEncodeProfile(&wide, npc, out, sizeof(out));
        RSCACHE_CHECK(w == 6 && out[0] == 13 && out[1] == 0xFF && out[2] == 0xFF &&
                      out[3] == 0xFF && out[4] == 0xFF);
        RSCache_Dat2ConfigNpcFree(npc);
    }

    /* obj: 161, two seq ids. */
    n = 0;
    in[n++] = 161;
    n = put2(in, n, 2);
    n = put4(in, n, 70000);
    n = put4(in, n, 12);
    in[n++] = 0;
    {
        struct RSCache_Dat2ConfigObj* obj =
            RSCache_Dat2ConfigObjNewDecodeProfile(&wide, (char*)in, n);

        RSCACHE_CHECK(obj != NULL);
        RSCACHE_CHECK_EQ(obj->op161_count, 2);
        RSCACHE_CHECK_EQ(obj->op161[0], 70000);
        w = RSCache_Dat2ConfigObjEncodeProfile(&wide, obj, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigObjEncodeProfile(&narrow, obj, out, sizeof(out)), 0);
        RSCache_Dat2ConfigObjFree(obj);
    }

    /* spotanim: 2 anim 70000. */
    n = 0;
    in[n++] = 2;
    n = put4(in, n, 70000);
    in[n++] = 0;
    {
        struct RSCache_Dat2ConfigSpotanim* spot =
            RSCache_Dat2ConfigSpotanimNewDecodeProfile(&wide, (char*)in, n);

        RSCACHE_CHECK(spot != NULL);
        RSCACHE_CHECK_EQ(spot->anim, 70000);
        w = RSCache_Dat2ConfigSpotanimEncodeProfile(&wide, spot, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCache_Dat2ConfigSpotanimFree(spot);
    }
    RSCACHE_CHECK(RSCache_OpFormVerify(wide.rev->misc.spotanim));
}

/* One conditional op at `code`: index 2, varp `varp`, varbit `varbit` (each
 * `width` bytes), values 1..5, text "Open". */
static int
cond_op_record(
    uint8_t* b,
    int code,
    int width,
    int varp,
    int varbit)
{
    int n = 0;

    b[n++] = (uint8_t)code;
    b[n++] = 2;
    n = width == 4 ? put4(b, n, varp) : put2(b, n, varp);
    n = width == 4 ? put4(b, n, varbit) : put2(b, n, varbit);
    n = put4(b, n, 1);
    n = put4(b, n, 5);
    memcpy(b + n, "Open", 5);
    n += 5;
    b[n++] = 0;
    return n;
}

/* Varp and varbit ids (RSCACHE_WIDE_VARP, RSCACHE_WIDE_VARBIT): the
 * conditional ops of loc (101), npc (252) and obj (201), and the varbit
 * record's basevar, four bytes in the set's forms; -1 is none in a record at
 * either width (the narrow layouts spell it 65535). */
static void
test_var(void)
{
    RSCACHE_TEST_GROUP("var");
    struct RSCache wide = wide243(RSCACHE_WIDE_ALL);
    struct RSCache narrow = plain243();
    uint8_t in[64];
    uint8_t out[512];
    int n;
    uint32_t w;

    RSCACHE_CHECK_EQ(RSCache_WideTypeBit("varp", 4), RSCACHE_WIDE_VARP);
    RSCACHE_CHECK_EQ(RSCache_WideTypeBit("varbit", 6), RSCACHE_WIDE_VARBIT);
    RSCACHE_CHECK(RSCACHE_WIDE_ALL & RSCACHE_WIDE_VARP);
    RSCACHE_CHECK(RSCACHE_WIDE_ALL & RSCACHE_WIDE_VARBIT);
    RSCACHE_CHECK_EQ(strcmp(wide.rev->name, "osrs243_loc_npc_obj_seq_varp_varbit"), 0);

    /* loc 101: varp 70000, varbit none. */
    n = cond_op_record(in, 101, 4, 70000, -1);
    {
        struct RSCache_Dat2ConfigLoc* loc = RSCache_Dat2ConfigLocNewDecodeProfile(&wide, (char*)in, n);
        RSCACHE_CHECK(loc != NULL);
        RSCACHE_CHECK_EQ(loc->entity_ops.cond_ops_count, 1);
        RSCACHE_CHECK_EQ(loc->entity_ops.cond_ops[0].varp_id, 70000);
        RSCACHE_CHECK_EQ(loc->entity_ops.cond_ops[0].varbit_id, -1);
        w = RSCache_Dat2ConfigLocEncode(&wide, loc, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK(RSCache_Dat2ConfigLocEncodeBound(loc) >= w);
        /* The narrow form's two bytes cannot hold 70000. */
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigLocEncode(&narrow, loc, out, sizeof(out)), 0);
        RSCache_Dat2ConfigLocFree(loc);
    }
    /* Narrow unchanged: 65535 is none, read as -1 and written back as 65535. */
    n = cond_op_record(in, 101, 2, 300, 0xFFFF);
    {
        struct RSCache_Dat2ConfigLoc* loc = RSCache_Dat2ConfigLocNewDecodeProfile(&narrow, (char*)in, n);
        RSCACHE_CHECK(loc != NULL);
        RSCACHE_CHECK_EQ(loc->entity_ops.cond_ops[0].varp_id, 300);
        RSCACHE_CHECK_EQ(loc->entity_ops.cond_ops[0].varbit_id, -1);
        w = RSCache_Dat2ConfigLocEncode(&narrow, loc, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        /* And wide, none stays none (-1, not 65535). */
        w = RSCache_Dat2ConfigLocEncode(&wide, loc, out, sizeof(out));
        struct RSCache_Dat2ConfigLoc* back = RSCache_Dat2ConfigLocNewDecodeProfile(&wide, (char*)out, (int)w);
        RSCACHE_CHECK_EQ(back->entity_ops.cond_ops[0].varp_id, 300);
        RSCACHE_CHECK_EQ(back->entity_ops.cond_ops[0].varbit_id, -1);
        RSCache_Dat2ConfigLocFree(back);
        RSCache_Dat2ConfigLocFree(loc);
    }

    /* npc 252: varp none, varbit 0x123456. */
    n = cond_op_record(in, 252, 4, -1, 0x123456);
    {
        struct RSCache_Dat2ConfigNpc* npc = RSCache_Dat2ConfigNpcNewDecodeProfile(&wide, (char*)in, n);
        RSCACHE_CHECK(npc != NULL);
        RSCACHE_CHECK_EQ(npc->entity_ops.cond_ops_count, 1);
        RSCACHE_CHECK_EQ(npc->entity_ops.cond_ops[0].varp_id, -1);
        RSCACHE_CHECK_EQ(npc->entity_ops.cond_ops[0].varbit_id, 0x123456);
        w = RSCache_Dat2ConfigNpcEncodeProfile(&wide, npc, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK(RSCache_Dat2ConfigNpcEncodeBound(npc) >= w);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigNpcEncodeProfile(&narrow, npc, out, sizeof(out)), 0);
        RSCache_Dat2ConfigNpcFree(npc);
    }

    /* obj 201: varp 65535 is an id wide (not none), varbit 7. */
    n = cond_op_record(in, 201, 4, 65535, 7);
    {
        struct RSCache_Dat2ConfigObj* obj = RSCache_Dat2ConfigObjNewDecodeProfile(&wide, (char*)in, n);
        RSCACHE_CHECK(obj != NULL);
        RSCACHE_CHECK_EQ(obj->entity_ops.cond_ops[0].varp_id, 65535);
        w = RSCache_Dat2ConfigObjEncodeProfile(&wide, obj, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK(RSCache_Dat2ConfigObjEncodeBound(obj) >= w);
        /* Narrow, 65535 would read back as none. */
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigObjEncodeProfile(&narrow, obj, out, sizeof(out)), 0);
        RSCache_Dat2ConfigObjFree(obj);
    }

    /* The multiloc's varbit and varp: covered by test_loc's 98. A narrow 77
     * keeps two-byte vars under the set's form too (decode only). */

    /* varbit 1: basevar 70000, bits 3..9. */
    n = 0;
    in[n++] = 1;
    n = put4(in, n, 70000);
    in[n++] = 3;
    in[n++] = 9;
    in[n++] = 0;
    {
        struct RSCache_Dat2ConfigVarbit vb;

        memset(&vb, 0, sizeof(vb));
        RSCache_Dat2ConfigVarbitDecodeProfile(&wide, &vb, in, n);
        RSCACHE_CHECK_EQ(vb.basevar, 70000);
        RSCACHE_CHECK_EQ(vb.startbit, 3);
        RSCACHE_CHECK_EQ(vb.endbit, 9);
        RSCACHE_CHECK_EQ(vb._consumed, n);
        w = RSCache_Dat2ConfigVarbitEncodeProfile(&wide, &vb, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK(RSCache_Dat2ConfigVarbitEncodeBoundProfile(&wide, &vb) >= w);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigVarbitEncodeProfile(&narrow, &vb, out, sizeof(out)), 0);
        RSCache_Dat2ConfigVarbitFreeInplace(&vb);
    }
    /* Narrow unchanged: the profile form writes the legacy encoder's bytes. */
    n = 0;
    in[n++] = 1;
    n = put2(in, n, 1234);
    in[n++] = 0;
    in[n++] = 31;
    in[n++] = 0;
    {
        struct RSCache_Dat2ConfigVarbit vb;
        uint8_t legacy[64];

        memset(&vb, 0, sizeof(vb));
        RSCache_Dat2ConfigVarbitDecodeProfile(&narrow, &vb, in, n);
        RSCACHE_CHECK_EQ(vb.basevar, 1234);
        w = RSCache_Dat2ConfigVarbitEncodeProfile(&narrow, &vb, out, sizeof(out));
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(in, out, (size_t)n) == 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigVarbitEncode(&vb, legacy, sizeof(legacy)), w);
        RSCACHE_CHECK(memcmp(legacy, out, w) == 0);
        RSCache_Dat2ConfigVarbitFreeInplace(&vb);
    }
}

int
main(void)
{
    printf("wide id tests\n");
    test_profile();
    test_loc();
    test_npc();
    test_obj();
    test_derived_revisions();
    test_param();
    test_seq();
    test_var();
    return rscache_test_report("wide_ids");
}

/*
 * OldSchool revision 1 — the February 2013 launch cache, end to end.
 *
 * Opens `cache.osrs1` under the profile `[cache:boot] epoch=dat2 game=oldschool
 * revision=1` resolves to, and decodes EVERY record of every type the launch
 * client reads: all config groups, every interface component, every model,
 * framemap and frame, every map square (locs through their XTEA keys), every
 * sprite pack, texture, font metric and clientscript. Sound effects and music
 * are swept by test_sound and test_music, which list this cache too.
 *
 * Per record, three things are measured:
 *
 *   consumed  the decode landed exactly on the end of the record. A decoder
 *             reading the wrong shape almost never does, so this is the sharp
 *             signal; it is ASSERTED for every type that reports consumption.
 *   stable    decode(encode(decode(x))) re-encodes to the same bytes: nothing
 *             the encoder writes is lost on the way back in. ASSERTED.
 *   exact     encode(decode(x)) == x, byte for byte. Reported, and asserted
 *             only for the types whose encoder reproduces the packer's field
 *             order; elsewhere a shortfall is ordering (see README).
 *
 * Then a handful of records whose values are common knowledge are checked by
 * value, so a field landing in the wrong slot cannot hide behind a decode that
 * merely consumed the right number of bytes.
 *
 *   make -C 3rd/rscache build/test_osrs1 && 3rd/rscache/build/test_osrs1 cache.osrs1
 *
 * Skips, loudly, when the cache directory is absent.
 */
#include "rscache_test.h"

#include <rscache.h>

#include <stdlib.h>
#include <string.h>

#ifndef RSCACHE_TEST_REPO_ROOT
#define RSCACHE_TEST_REPO_ROOT "../.."
#endif

static struct RSCache g_profile;
static struct RSCache_Dat2Disk* g_disk;

struct tally
{
    const char* name;
    int records;
    int consumed;
    int stable;
    int exact;
    int failed;
    /* Assert `exact == records` as well. */
    bool want_exact;
    /* The type has no consumption measure; `exact` stands in for it. */
    bool no_consumed;
};

static void
tally_report(const struct tally* t)
{
    printf(
        "   %-12s records=%-6d consumed=%-6d stable=%-6d exact=%-6d (%3d%%) failed=%d\n",
        t->name,
        t->records,
        t->no_consumed ? t->exact : t->consumed,
        t->stable,
        t->exact,
        t->records ? (int)((long long)t->exact * 100 / t->records) : 0,
        t->failed);
    RSCACHE_CHECK(t->records > 0);
    RSCACHE_CHECK_EQ(t->failed, 0);
    if( !t->no_consumed )
        RSCACHE_CHECK_EQ(t->consumed, t->records);
    RSCACHE_CHECK_EQ(t->stable, t->records);
    if( t->want_exact || t->no_consumed )
        RSCACHE_CHECK_EQ(t->exact, t->records);
}

/* Score one record's two encodes against its source. */
static void
tally_bytes(
    struct tally* t,
    const uint8_t* src,
    int src_size,
    const uint8_t* first,
    uint32_t first_size,
    const uint8_t* second,
    uint32_t second_size)
{
    if( first_size == 0 || second_size == 0 )
    {
        t->failed++;
        return;
    }
    if( first_size == second_size && memcmp(first, second, first_size) == 0 )
        t->stable++;
    if( first_size == (uint32_t)src_size && memcmp(first, src, first_size) == 0 )
        t->exact++;
}

/* --- group loading -------------------------------------------------------- */

struct group
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* files;
};

static bool
group_load(
    int table,
    int group_id,
    uint32_t* key,
    struct group* out)
{
    memset(out, 0, sizeof(*out));
    out->archive = key ? RSCache_Dat2DiskArchiveNewLoadDecrypted(g_disk, table, group_id, key)
                       : RSCache_Dat2DiskArchiveNewLoad(g_disk, table, group_id);
    if( !out->archive )
        return false;
    RSCache_Dat2DiskArchiveInitMetadata(g_disk, out->archive);
    out->files = RSCache_FileListNewFromDecode(
        out->archive->data, out->archive->data_size, out->archive->file_count);
    if( !out->files )
    {
        RSCache_Dat2DiskArchiveFree(out->archive);
        return false;
    }
    return true;
}

static void
group_free(struct group* g)
{
    RSCache_FileListFree(g->files);
    RSCache_Dat2DiskArchiveFree(g->archive);
}

/* File id of position `i` — groups may be sparse. */
static int
group_file_id(
    const struct group* g,
    int i)
{
    return g->archive->file_ids ? g->archive->file_ids[i] : i;
}

/* --- configs -------------------------------------------------------------- */

#define SCRATCH_SIZE (1u << 20)
static uint8_t g_enc1[SCRATCH_SIZE];
static uint8_t g_enc2[SCRATCH_SIZE];

typedef void (*config_visitor)(int id, const uint8_t* data, int size, struct tally* t);

static void
scan_config(
    int kind,
    config_visitor visit,
    struct tally* t)
{
    struct group g;
    if( !group_load(RSCACHE_DAT2_OSRS_TABLE_CONFIGS, kind, NULL, &g) )
    {
        t->failed++;
        return;
    }
    for( int i = 0; i < g.files->file_count; i++ )
    {
        t->records++;
        visit(
            group_file_id(&g, i), (const uint8_t*)g.files->files[i], g.files->file_sizes[i], t);
    }
    group_free(&g);
}

static void
visit_underlay(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigUnderlay a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    if( RSCache_Dat2ConfigUnderlayDecodeInplaceProfile(&g_profile, &a, (char*)data, size) == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigUnderlayEncode(&a, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigUnderlayDecodeInplaceProfile(&g_profile, &b, (char*)g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigUnderlayEncode(&b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    RSCache_Dat2ConfigUnderlayFreeInplace(&a);
    RSCache_Dat2ConfigUnderlayFreeInplace(&b);
    (void)id;
}

static void
visit_overlay(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigOverlay a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    RSCACHE_CHECK(RSCache_Dat2ConfigOverlayHasEncoder(&g_profile));
    if( RSCache_Dat2ConfigOverlayDecodeInplaceProfile(&g_profile, &a, (char*)data, size) == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigOverlayEncode(&a, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigOverlayDecodeInplaceProfile(&g_profile, &b, (char*)g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigOverlayEncode(&b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    RSCache_Dat2ConfigOverlayFreeInplace(&a);
    RSCache_Dat2ConfigOverlayFreeInplace(&b);
    (void)id;
}

static void
visit_idk(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigIdk a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    RSCache_Dat2ConfigIdkDecodeInplace(&a, (char*)data, size);
    if( a._consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigIdkEncodeProfile(&g_profile, &a, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigIdkDecodeInplace(&b, (char*)g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigIdkEncodeProfile(&g_profile, &b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    RSCache_Dat2ConfigIdkFreeInplace(&a);
    RSCache_Dat2ConfigIdkFreeInplace(&b);
    (void)id;
}

static void
visit_inv(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigInv a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    RSCache_Dat2ConfigInvDecodeInplace(&a, data, size);
    if( a._consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigInvEncode(&a, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigInvDecodeInplace(&b, g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigInvEncode(&b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    RSCache_Dat2ConfigInvFreeInplace(&a);
    RSCache_Dat2ConfigInvFreeInplace(&b);
    (void)id;
}

static void
visit_enum(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigEnum a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    RSCache_Dat2ConfigEnumDecodeInplace(&a, data, size);
    if( a._consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigEnumEncode(&a, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigEnumDecodeInplace(&b, g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigEnumEncode(&b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    RSCache_Dat2ConfigEnumFreeInplace(&a);
    RSCache_Dat2ConfigEnumFreeInplace(&b);
    (void)id;
}

static void
visit_varbit(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigVarbit a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    RSCache_Dat2ConfigVarbitDecodeInplace(&a, data, size);
    if( a._consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigVarbitEncode(&a, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigVarbitDecodeInplace(&b, g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigVarbitEncode(&b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    RSCache_Dat2ConfigVarbitFreeInplace(&a);
    RSCache_Dat2ConfigVarbitFreeInplace(&b);
    (void)id;
}

static void
visit_varplayer(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigVarplayer a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    RSCache_Dat2ConfigVarplayerDecodeInplace(&a, data, size);
    if( a._consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigVarplayerEncode(&a, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigVarplayerDecodeInplace(&b, g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigVarplayerEncode(&b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    (void)id;
}

static void
visit_varclient(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigVarclient a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    RSCache_Dat2ConfigVarclientDecodeInplace(&a, data, size);
    if( a._consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigVarclientEncode(&a, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigVarclientDecodeInplace(&b, g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigVarclientEncode(&b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    (void)id;
}

static void
visit_spotanim(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigSpotanim* a =
        RSCache_Dat2ConfigSpotanimNewDecodeProfile(&g_profile, (char*)data, size);
    if( a->_consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigSpotanimEncodeProfile(&g_profile, a, g_enc1, SCRATCH_SIZE);
    struct RSCache_Dat2ConfigSpotanim* b =
        RSCache_Dat2ConfigSpotanimNewDecodeProfile(&g_profile, (char*)g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigSpotanimEncodeProfile(&g_profile, b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    RSCache_Dat2ConfigSpotanimFree(a);
    RSCache_Dat2ConfigSpotanimFree(b);
    (void)id;
}

static void
visit_sequence(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigSequence a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    RSCache_Dat2ConfigSequenceDecodeProfile(&a, &g_profile, (char*)data, size);
    if( a._consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigSequenceEncode(&g_profile, &a, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigSequenceDecodeProfile(&b, &g_profile, (char*)g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigSequenceEncode(&g_profile, &b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    RSCache_Dat2ConfigSequenceFreeInplace(&a);
    RSCache_Dat2ConfigSequenceFreeInplace(&b);
    (void)id;
}

static struct RSCache_Dat2ConfigObj* g_obj995;
static struct RSCache_Dat2ConfigObj* g_obj4151;
static struct RSCache_Dat2ConfigObj* g_obj1351;

static void
visit_obj(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigObj* a =
        RSCache_Dat2ConfigObjNewDecodeProfile(&g_profile, (char*)data, size);
    if( a->_consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigObjEncodeProfile(&g_profile, a, g_enc1, SCRATCH_SIZE);
    struct RSCache_Dat2ConfigObj* b =
        RSCache_Dat2ConfigObjNewDecodeProfile(&g_profile, (char*)g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigObjEncodeProfile(&g_profile, b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    RSCache_Dat2ConfigObjFree(b);
    if( id == 995 )
        g_obj995 = a;
    else if( id == 4151 )
        g_obj4151 = a;
    else if( id == 1351 )
        g_obj1351 = a;
    else
        RSCache_Dat2ConfigObjFree(a);
}

static int g_npc_hans = -1;
static int g_npc_man = -1;

static void
visit_npc(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigNpc* a =
        RSCache_Dat2ConfigNpcNewDecodeProfile(&g_profile, (char*)data, size);
    if( a->_consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigNpcEncodeProfile(&g_profile, a, g_enc1, SCRATCH_SIZE);
    struct RSCache_Dat2ConfigNpc* b =
        RSCache_Dat2ConfigNpcNewDecodeProfile(&g_profile, (char*)g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigNpcEncodeProfile(&g_profile, b, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    if( a->name && strcmp(a->name, "Hans") == 0 && g_npc_hans < 0 )
        g_npc_hans = id;
    if( id == 3 && a->name && strcmp(a->name, "Man") == 0 )
        g_npc_man = id;
    RSCache_Dat2ConfigNpcFree(a);
    RSCache_Dat2ConfigNpcFree(b);
}

static char g_loc1276_name[64];
static char g_loc1530_name[64];
static char g_loc1530_op0[64];

static void
visit_loc(
    int id,
    const uint8_t* data,
    int size,
    struct tally* t)
{
    struct RSCache_Dat2ConfigLoc la, lb;
    struct RSCache_Dat2ConfigLoc* a = &la;
    memset(&la, 0, sizeof(la));
    memset(&lb, 0, sizeof(lb));
    RSCache_Dat2ConfigLocDecodeInplace(&g_profile, &la, (char*)data, size);
    if( la._consumed == size )
        t->consumed++;
    uint32_t n1 = RSCache_Dat2ConfigLocEncode(&g_profile, &la, g_enc1, SCRATCH_SIZE);
    RSCache_Dat2ConfigLocDecodeInplace(&g_profile, &lb, (char*)g_enc1, (int)n1);
    uint32_t n2 = RSCache_Dat2ConfigLocEncode(&g_profile, &lb, g_enc2, SCRATCH_SIZE);
    tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
    if( id == 1276 && a->name )
        snprintf(g_loc1276_name, sizeof(g_loc1276_name), "%s", a->name);
    if( id == 1530 )
    {
        snprintf(g_loc1530_name, sizeof(g_loc1530_name), "%s", a->name ? a->name : "");
        snprintf(
            g_loc1530_op0, sizeof(g_loc1530_op0), "%s", a->actions[0] ? a->actions[0] : "");
    }
    RSCache_Dat2ConfigLocFreeInplace(&la);
    RSCache_Dat2ConfigLocFreeInplace(&lb);
}

/* Config groups the launch client never reads (its configs only consult 1, 3,
 * 4, 5, 6, 8, 9, 10, 12, 13, 14 and 16): in this cache every record in them is
 * the one-byte empty record. Asserted so a decoder is never needed for them
 * unnoticed. */
static void
test_unread_config_groups(void)
{
    static const int UNREAD[] = { 2, 11, 15, 18, 19, 20, 21, 22, 23, 24, 25 };
    RSCACHE_TEST_GROUP("unread config groups are empty");
    for( size_t k = 0; k < sizeof(UNREAD) / sizeof(UNREAD[0]); k++ )
    {
        struct group g;
        if( !group_load(RSCACHE_DAT2_OSRS_TABLE_CONFIGS, UNREAD[k], NULL, &g) )
            continue;
        int nonempty = 0;
        for( int i = 0; i < g.files->file_count; i++ )
            if( !(g.files->file_sizes[i] == 1 && g.files->files[i][0] == 0) )
                nonempty++;
        if( nonempty )
            printf("   group %d: %d non-empty records\n", UNREAD[k], nonempty);
        RSCACHE_CHECK_EQ(nonempty, 0);
        group_free(&g);
    }
}

static void
test_configs(void)
{
    struct config_case
    {
        const char* name;
        int kind;
        config_visitor visit;
        bool want_exact;
        bool no_consumed;
    };
    /* want_exact: the encoder reproduces Jagex's field order for these types on
     * this cache. The opcode-stream types below it re-encode in the encoder's
     * own order, so their shortfall is ordering, not loss — `stable` covers loss. */
    static const struct config_case CASES[] = {
        { "underlay", RSCACHE_DAT2_CONFIG_KIND_UNDERLAY, visit_underlay, true, false },
        { "overlay", RSCACHE_DAT2_CONFIG_KIND_OVERLAY, visit_overlay, false, false },
        { "idk", RSCACHE_DAT2_CONFIG_KIND_IDENTKIT, visit_idk, true, false },
        { "inv", RSCACHE_DAT2_CONFIG_KIND_INV, visit_inv, true, false },
        { "enum", RSCACHE_DAT2_CONFIG_KIND_ENUM, visit_enum, true, false },
        { "varbit", RSCACHE_DAT2_CONFIG_KIND_VARBIT, visit_varbit, true, false },
        { "varplayer", RSCACHE_DAT2_CONFIG_KIND_VARPLAYER, visit_varplayer, true, false },
        { "varclient", RSCACHE_DAT2_CONFIG_KIND_VARCLIENT, visit_varclient, true, false },
        { "spotanim", RSCACHE_DAT2_CONFIG_KIND_SPOTANIM, visit_spotanim, false, false },
        { "sequence", RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, visit_sequence, false, false },
        { "obj", RSCACHE_DAT2_CONFIG_KIND_OBJECT, visit_obj, false, false },
        { "npc", RSCACHE_DAT2_CONFIG_KIND_NPC, visit_npc, false, false },
        { "loc", RSCACHE_DAT2_CONFIG_KIND_LOCS, visit_loc, false, false },
    };

    RSCACHE_TEST_GROUP("configs (table 2)");
    for( size_t c = 0; c < sizeof(CASES) / sizeof(CASES[0]); c++ )
    {
        struct tally t = { 0 };
        t.name = CASES[c].name;
        t.want_exact = CASES[c].want_exact;
        t.no_consumed = CASES[c].no_consumed;
        scan_config(CASES[c].kind, CASES[c].visit, &t);
        tally_report(&t);
    }
}

static void
test_config_values(void)
{
    RSCACHE_TEST_GROUP("config spot checks");

    RSCACHE_CHECK(g_obj995 != NULL);
    if( g_obj995 )
    {
        RSCACHE_CHECK_STR_EQ(g_obj995->name, "Coins");
        RSCACHE_CHECK_EQ(g_obj995->stacking_behaviour, 1);
        /* Coins draw a different model per stack size: opcodes 100-109. */
        RSCACHE_CHECK(g_obj995->count_obj[0] > 0);
        RSCACHE_CHECK(g_obj995->count_co[0] > 1);
        RSCache_Dat2ConfigObjFree(g_obj995);
    }
    RSCACHE_CHECK(g_obj4151 != NULL);
    if( g_obj4151 )
    {
        RSCACHE_CHECK_STR_EQ(g_obj4151->name, "Abyssal whip");
        RSCACHE_CHECK(g_obj4151->is_members);
        RSCACHE_CHECK_EQ(g_obj4151->cost, 120001);
        RSCACHE_CHECK_STR_EQ(g_obj4151->if_actions[1], "Wield");
        RSCACHE_CHECK(g_obj4151->male_model_0 > 0);
        RSCache_Dat2ConfigObjFree(g_obj4151);
    }
    RSCACHE_CHECK(g_obj1351 != NULL);
    if( g_obj1351 )
    {
        RSCACHE_CHECK_STR_EQ(g_obj1351->name, "Bronze axe");
        RSCache_Dat2ConfigObjFree(g_obj1351);
    }

    RSCACHE_CHECK(g_npc_hans >= 0);
    RSCACHE_CHECK_EQ(g_npc_man, 3);
    printf("   npc \"Hans\" is id %d\n", g_npc_hans);

    RSCACHE_CHECK_STR_EQ(g_loc1276_name, "Tree");
    RSCACHE_CHECK_STR_EQ(g_loc1530_name, "Door");
    RSCACHE_CHECK_STR_EQ(g_loc1530_op0, "Open");
}

/* --- interfaces ----------------------------------------------------------- */

static void
test_interfaces(void)
{
    RSCACHE_TEST_GROUP("interfaces (table 3)");
    struct RSCache_ReferenceTable* table = g_disk->tables[RSCACHE_DAT2_OSRS_TABLE_INTERFACES];
    RSCACHE_CHECK(table != NULL);
    if( !table )
        return;

    struct RSCache_Dat2ComponentDecodeRev rev =
        RSCache_Dat2ComponentDecodeRevFromProfile(&g_profile, table->version);
    RSCACHE_CHECK(rev.form == &component_osrs_launch_v1);

    struct tally if1 = { .name = "if1", .want_exact = false };
    struct tally if3 = { .name = "if3", .want_exact = true };
    bool found_login_text = false;
    int interfaces = 0;

    for( int k = 0; k < table->id_count; k++ )
    {
        int iface = table->ids[k];
        struct group g;
        if( !group_load(RSCACHE_DAT2_OSRS_TABLE_INTERFACES, iface, NULL, &g) )
        {
            if1.failed++;
            continue;
        }
        interfaces++;
        for( int i = 0; i < g.files->file_count; i++ )
        {
            uint8_t* data = (uint8_t*)g.files->files[i];
            int size = g.files->file_sizes[i];
            int packed = (iface << 16) | group_file_id(&g, i);
            bool is_if3 = size > 0 && data[0] == 0xFF;
            struct tally* t = is_if3 ? &if3 : &if1;
            t->records++;

            struct RSCache_Dat2Component a, b;
            struct RSCache_Buffer buf;
            RSCache_Dat2ComponentInit(&a);
            a.id = packed;
            RSCache_BufferInit(&buf, data, (uint32_t)size);
            if( is_if3 )
                RSCache_Dat2ComponentDecodeIf3(&a, &buf, rev);
            else
                RSCache_Dat2ComponentDecodeIf1(&a, &buf, rev);
            if( buf.position == (uint32_t)size )
                t->consumed++;

            if( a.text && strstr(a.text, "Welcome to RuneScape") )
                found_login_text = true;

            uint32_t n1 = RSCache_Dat2ComponentEncodeIf3(&a, rev, g_enc1, SCRATCH_SIZE);
            RSCache_Dat2ComponentInit(&b);
            b.id = packed;
            RSCache_BufferInit(&buf, g_enc1, n1);
            if( is_if3 )
                RSCache_Dat2ComponentDecodeIf3(&b, &buf, rev);
            else
                RSCache_Dat2ComponentDecodeIf1(&b, &buf, rev);
            uint32_t n2 = RSCache_Dat2ComponentEncodeIf3(&b, rev, g_enc2, SCRATCH_SIZE);
            tally_bytes(t, data, size, g_enc1, n1, g_enc2, n2);
            RSCache_Dat2ComponentFree(&a);
            RSCache_Dat2ComponentFree(&b);
        }
        group_free(&g);
    }
    printf("   %d interfaces\n", interfaces);
    tally_report(&if1);
    tally_report(&if3);
    /* The welcome screen's greeting: a text field the IF1 reader must land on. */
    RSCACHE_CHECK(found_login_text);
}

/* --- models, framemaps, frames -------------------------------------------- */

static void
test_models(void)
{
    RSCACHE_TEST_GROUP("models (table 7)");
    struct RSCache_ReferenceTable* table = g_disk->tables[RSCACHE_DAT2_OSRS_TABLE_MODELS];
    struct tally t = { .name = "model", .no_consumed = true };
    for( int k = 0; k < table->id_count; k++ )
    {
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(g_disk, RSCACHE_DAT2_OSRS_TABLE_MODELS, table->ids[k]);
        t.records++;
        if( !archive )
        {
            t.failed++;
            continue;
        }
        struct RSCache_ModelProvenance* prov = NULL;
        struct RSCache_Model* a = RSCache_ModelNewDecodeProfileProvenance(
            &g_profile, (uint8_t*)archive->data, archive->data_size, &prov);
        if( !a )
        {
            t.failed++;
            RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        uint32_t n1 = RSCache_ModelEncode(&g_profile, a, prov, g_enc1, SCRATCH_SIZE);
        struct RSCache_ModelProvenance* prov2 = NULL;
        struct RSCache_Model* b =
            RSCache_ModelNewDecodeProfileProvenance(&g_profile, g_enc1, (int)n1, &prov2);
        uint32_t n2 = b ? RSCache_ModelEncode(&g_profile, b, prov2, g_enc2, SCRATCH_SIZE) : 0;
        tally_bytes(
            &t, (const uint8_t*)archive->data, archive->data_size, g_enc1, n1, g_enc2, n2);
        RSCache_ModelProvenanceFree(prov);
        RSCache_ModelProvenanceFree(prov2);
        RSCache_ModelFree(a);
        RSCache_ModelFree(b);
        RSCache_Dat2DiskArchiveFree(archive);
    }
    tally_report(&t);
}

static void
test_animations(void)
{
    RSCACHE_TEST_GROUP("framemaps (table 1) and frames (table 0)");
    struct RSCache_ReferenceTable* maps = g_disk->tables[RSCACHE_DAT2_OSRS_TABLE_SKELETONS];
    struct RSCache_ReferenceTable* frames = g_disk->tables[RSCACHE_DAT2_OSRS_TABLE_ANIMATIONS];

    int map_capacity = 0;
    for( int k = 0; k < maps->id_count; k++ )
        if( maps->ids[k] + 1 > map_capacity )
            map_capacity = maps->ids[k] + 1;
    struct RSCache_Dat2Framemap** framemaps = calloc((size_t)map_capacity, sizeof(*framemaps));
    assert(framemaps);

    struct tally fm = { .name = "framemap", .no_consumed = true };
    for( int k = 0; k < maps->id_count; k++ )
    {
        int id = maps->ids[k];
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(g_disk, RSCACHE_DAT2_OSRS_TABLE_SKELETONS, id);
        fm.records++;
        if( !archive )
        {
            fm.failed++;
            continue;
        }
        struct RSCache_Dat2Framemap* a = RSCache_Dat2FramemapNewDecodeProfile(
            &g_profile, id, archive->data, archive->data_size);
        uint32_t n1 = RSCache_Dat2FramemapEncode(a, g_enc1, SCRATCH_SIZE);
        struct RSCache_Dat2Framemap* b =
            RSCache_Dat2FramemapNewDecodeProfile(&g_profile, id, (char*)g_enc1, (int)n1);
        uint32_t n2 = RSCache_Dat2FramemapEncode(b, g_enc2, SCRATCH_SIZE);
        tally_bytes(
            &fm, (const uint8_t*)archive->data, archive->data_size, g_enc1, n1, g_enc2, n2);
        RSCache_Dat2FramemapFree(b);
        framemaps[id] = a;
        RSCache_Dat2DiskArchiveFree(archive);
    }
    tally_report(&fm);

    struct tally fr = { .name = "frame", .no_consumed = true };
    for( int k = 0; k < frames->id_count; k++ )
    {
        struct group g;
        if( !group_load(RSCACHE_DAT2_OSRS_TABLE_ANIMATIONS, frames->ids[k], NULL, &g) )
        {
            fr.failed++;
            continue;
        }
        for( int i = 0; i < g.files->file_count; i++ )
        {
            char* data = g.files->files[i];
            int size = g.files->file_sizes[i];
            fr.records++;
            int fm_id = RSCache_Dat2FrameFramemapIdFromFileProfile(&g_profile, data, size);
            if( fm_id < 0 || fm_id >= map_capacity || !framemaps[fm_id] )
            {
                fr.failed++;
                continue;
            }
            struct RSCache_Dat2Frame* a =
                RSCache_Dat2FrameNewDecodeProfile(&g_profile, 0, framemaps[fm_id], data, size);
            uint32_t n1 = RSCache_Dat2FrameEncodeProfile(
                &g_profile, a, framemaps[fm_id], g_enc1, SCRATCH_SIZE);
            struct RSCache_Dat2Frame* b = RSCache_Dat2FrameNewDecodeProfile(
                &g_profile, 0, framemaps[fm_id], (char*)g_enc1, (int)n1);
            uint32_t n2 = RSCache_Dat2FrameEncodeProfile(
                &g_profile, b, framemaps[fm_id], g_enc2, SCRATCH_SIZE);
            tally_bytes(&fr, (const uint8_t*)data, size, g_enc1, n1, g_enc2, n2);
            RSCache_Dat2FrameFree(a);
            RSCache_Dat2FrameFree(b);
        }
        group_free(&g);
    }
    tally_report(&fr);

    for( int i = 0; i < map_capacity; i++ )
        RSCache_Dat2FramemapFree(framemaps[i]);
    free(framemaps);
}

/* --- maps ------------------------------------------------------------------ */

static void
test_maps(const char* cache_path)
{
    RSCACHE_TEST_GROUP("maps (table 5)");
    char keys_path[1024];
    snprintf(keys_path, sizeof(keys_path), "%s/xteas.json", cache_path);
    int key_count = RSCache_XteaConfigLoadKeys(keys_path);
    if( key_count < 0 )
    {
        printf(
            "   SKIPPED maps: %s missing (python3 3rd/rscache/tools/xteas_from_openrs2.py "
            "%s)\n",
            keys_path,
            cache_path);
        RSCACHE_CHECK(key_count >= 0);
        return;
    }
    printf("   %d keys loaded\n", key_count);
    RSCACHE_CHECK(RSCache_MapLocsEncrypted(&g_profile));
    RSCACHE_CHECK_EQ(RSCache_MapTerrainFlags(&g_profile), RSCACHE_MAP_TERRAIN_DECODE_U8);

    int tflags = RSCache_MapTerrainFlags(&g_profile) | RSCACHE_MAP_TERRAIN_DECODE_NO_FIXUP;
    struct tally terrain = { .name = "terrain", .no_consumed = true };
    struct tally locs = { .name = "locs", .no_consumed = true };
    int squares = 0;
    long long placed = 0;
    int lumbridge_locs = 0;

    for( int x = 0; x < 256; x++ )
    {
        for( int z = 0; z < 256; z++ )
        {
            if( !RSCache_MapSquareExists(g_disk, x, z) )
                continue;
            squares++;

            struct RSCache_Dat2DiskArchive* m = RSCache_MapTerrainArchiveNewLoad(g_disk, x, z);
            terrain.records++;
            if( !m )
                terrain.failed++;
            else
            {
                struct RSCache_MapTerrain* a =
                    RSCache_MapTerrainNewFromDecodeFlags(m->data, m->data_size, x, z, tflags);
                uint32_t n1 = RSCache_MapTerrainEncode(a, tflags, g_enc1, SCRATCH_SIZE);
                struct RSCache_MapTerrain* b = RSCache_MapTerrainNewFromDecodeFlags(
                    (char*)g_enc1, (int)n1, x, z, tflags);
                uint32_t n2 = RSCache_MapTerrainEncode(b, tflags, g_enc2, SCRATCH_SIZE);
                tally_bytes(
                    &terrain, (const uint8_t*)m->data, m->data_size, g_enc1, n1, g_enc2, n2);
                RSCache_MapTerrainFree(a);
                RSCache_MapTerrainFree(b);
                RSCache_Dat2DiskArchiveFree(m);
            }

            struct RSCache_Dat2DiskArchive* l = RSCache_MapLocsArchiveNewLoad(g_disk, x, z);
            locs.records++;
            if( !l )
                locs.failed++;
            else
            {
                struct RSCache_MapLocs* a = RSCache_MapLocsNewDecode(l->data, l->data_size);
                placed += a->locs_count;
                if( x == 50 && z == 50 )
                    lumbridge_locs = a->locs_count;
                uint32_t n1 = RSCache_MapLocsEncode(a, g_enc1, SCRATCH_SIZE);
                struct RSCache_MapLocs* b = RSCache_MapLocsNewDecode((char*)g_enc1, (int)n1);
                uint32_t n2 = RSCache_MapLocsEncode(b, g_enc2, SCRATCH_SIZE);
                tally_bytes(
                    &locs, (const uint8_t*)l->data, l->data_size, g_enc1, n1, g_enc2, n2);
                RSCache_MapLocsFree(a);
                RSCache_MapLocsFree(b);
                RSCache_Dat2DiskArchiveFree(l);
            }
        }
    }
    printf("   %d squares, %lld locs placed\n", squares, placed);
    tally_report(&terrain);
    tally_report(&locs);
    /* Lumbridge (square 50_50) is dense with locs; a wrong key reads as none. */
    RSCACHE_CHECK(lumbridge_locs > 500);
    RSCache_XteaConfigCleanupKeys();
}

/* --- sprites, textures, fonts --------------------------------------------- */

static void
test_sprites(void)
{
    RSCACHE_TEST_GROUP("sprites (table 8)");
    struct RSCache_ReferenceTable* table = g_disk->tables[RSCACHE_DAT2_OSRS_TABLE_SPRITES];
    struct tally t = { .name = "sprite pack", .no_consumed = false };
    /* The launch decoder knows only the two pixel orders, no alpha plane. */
    int alpha_packs = 0;
    for( int k = 0; k < table->id_count; k++ )
    {
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(g_disk, RSCACHE_DAT2_OSRS_TABLE_SPRITES, table->ids[k]);
        t.records++;
        if( !archive )
        {
            t.failed++;
            continue;
        }
        struct RSCache_Dat2SpritePack* a = RSCache_Dat2SpritePackNewDecodeProfile(
            &g_profile,
            (const unsigned char*)archive->data,
            archive->data_size,
            RSCACHE_SPRITELOAD_FLAG_NONE);
        if( !a )
        {
            t.failed++;
            RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        /* Exact consumption is structural here: the decoder reads the pixel
         * planes forward from 0 and the tables backward from the end, and the
         * two must meet. Re-encoding row-major changes the bytes of a
         * column-major sprite, so `consumed` is length-equality instead. */
        uint32_t n1 = RSCache_Dat2SpritePackEncode(a, g_enc1, SCRATCH_SIZE);
        if( n1 == (uint32_t)archive->data_size )
            t.consumed++;
        for( int i = 0; i < a->count; i++ )
            if( a->sprites[i].pixel_alphas )
            {
                for( int p = 0; p < a->sprites[i].crop_width * a->sprites[i].crop_height; p++ )
                    if( a->sprites[i].pixel_alphas[p] != 0xFF &&
                        a->sprites[i].palette_pixels[p] != 0 )
                    {
                        alpha_packs++;
                        i = a->count;
                        break;
                    }
            }
        struct RSCache_Dat2SpritePack* b = RSCache_Dat2SpritePackNewDecodeProfile(
            &g_profile, g_enc1, (int)n1, RSCACHE_SPRITELOAD_FLAG_NONE);
        uint32_t n2 = RSCache_Dat2SpritePackEncode(b, g_enc2, SCRATCH_SIZE);
        tally_bytes(
            &t, (const uint8_t*)archive->data, archive->data_size, g_enc1, n1, g_enc2, n2);
        RSCache_Dat2SpritePackFree(a);
        RSCache_Dat2SpritePackFree(b);
        RSCache_Dat2DiskArchiveFree(archive);
    }
    tally_report(&t);
    RSCACHE_CHECK_EQ(alpha_packs, 0);
}

static void
test_textures(void)
{
    RSCACHE_TEST_GROUP("textures (table 9)");
    RSCACHE_CHECK(RSCache_ProfileRev(&g_profile)->gfx.texture == &RSCACHE_TEXTURE_V1);
    struct group g;
    if( !group_load(RSCACHE_DAT2_OSRS_TABLE_TEXTURES, 0, NULL, &g) )
    {
        RSCACHE_CHECK(false);
        return;
    }
    struct tally t = { .name = "texture", .want_exact = true };
    for( int i = 0; i < g.files->file_count; i++ )
    {
        char* data = g.files->files[i];
        int size = g.files->file_sizes[i];
        t.records++;
        struct RSCache_Dat2Texture* a = RSCache_Dat2TextureNewDecodeProfile(&g_profile, data, size);
        int n = a->sprite_ids_count;
        /* The record is fixed-shape, so its length follows from its count. */
        int expect = 2 + 1 + 1 + 2 * n + (n > 1 ? 2 * (n - 1) : 0) + 4 * n + 2;
        if( n >= 1 && n <= 4 && expect == size )
            t.consumed++;
        uint32_t n1 = RSCache_Dat2TextureEncodeProfile(&g_profile, a, g_enc1, SCRATCH_SIZE);
        struct RSCache_Dat2Texture* b =
            RSCache_Dat2TextureNewDecodeProfile(&g_profile, (char*)g_enc1, (int)n1);
        uint32_t n2 = RSCache_Dat2TextureEncodeProfile(&g_profile, b, g_enc2, SCRATCH_SIZE);
        tally_bytes(&t, (const uint8_t*)data, size, g_enc1, n1, g_enc2, n2);
        RSCache_Dat2TextureFree(a);
        RSCache_Dat2TextureFree(b);
    }
    group_free(&g);
    tally_report(&t);
}

static void
test_fonts(void)
{
    RSCACHE_TEST_GROUP("font metrics (table 13)");
    struct RSCache_ReferenceTable* table = g_disk->tables[RSCACHE_DAT2_OSRS_TABLE_FONTS];
    int decoded = 0;
    for( int k = 0; k < table->id_count; k++ )
    {
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(g_disk, RSCACHE_DAT2_OSRS_TABLE_FONTS, table->ids[k]);
        RSCACHE_CHECK(archive != NULL);
        if( !archive )
            continue;
        struct RSCache_Dat2FontMetrics metrics;
        RSCACHE_CHECK_EQ(archive->data_size, RSCACHE_DAT2_FONT_METRICS_V1_SIZE);
        if( RSCache_Dat2FontMetricsDecodeProfile(
                &g_profile, (const uint8_t*)archive->data, archive->data_size, &metrics) &&
            metrics.ascent > 0 && metrics.advance['A'] > 0 )
            decoded++;
        /* Glyphs live in the sprite table under the same group id. */
        RSCACHE_CHECK(RSCache_ReferenceTableHasArchive(
            g_disk->tables[RSCACHE_DAT2_OSRS_TABLE_SPRITES], table->ids[k]));
        RSCache_Dat2DiskArchiveFree(archive);
    }
    printf("   %d of %d fonts decoded\n", decoded, table->id_count);
    RSCACHE_CHECK_EQ(decoded, table->id_count);
    RSCACHE_CHECK_EQ(table->id_count, 10);
}

/* --- clientscripts --------------------------------------------------------- */

static void
test_clientscripts(void)
{
    RSCACHE_TEST_GROUP("clientscripts (table 12)");
    const struct RSCache_ClientScriptForm* form = RSCache_ClientScriptProfileForm(&g_profile);
    RSCACHE_CHECK(form == &clientscript_launch_v1);
    struct RSCache_ReferenceTable* table = g_disk->tables[RSCACHE_DAT2_OSRS_TABLE_CLIENTSCRIPT];
    struct tally t = { .name = "script", .want_exact = true, .no_consumed = true };
    int strings = 0;
    for( int k = 0; k < table->id_count; k++ )
    {
        int id = table->ids[k];
        struct RSCache_Dat2DiskArchive* archive =
            RSCache_Dat2DiskArchiveNewLoad(g_disk, RSCACHE_DAT2_OSRS_TABLE_CLIENTSCRIPT, id);
        t.records++;
        if( !archive )
        {
            t.failed++;
            continue;
        }
        struct RSCache_ClientScript* a = RSCache_ClientScriptNewFromDecodeForm(
            id, (const uint8_t*)archive->data, archive->data_size, form, false);
        if( !a )
        {
            t.failed++;
            RSCache_Dat2DiskArchiveFree(archive);
            continue;
        }
        RSCACHE_CHECK_EQ(a->script.switch_table_count, 0);
        for( int i = 0; i < a->script.op_count; i++ )
            if( a->script.opcodes[i] == 3 && a->script.string_operands[i] )
                strings++;
        uint32_t n1 = RSCache_ClientScriptEncodeForm(a, form, g_enc1, SCRATCH_SIZE);
        struct RSCache_ClientScript* b =
            n1 ? RSCache_ClientScriptNewFromDecodeForm(id, g_enc1, (int)n1, form, false) : NULL;
        uint32_t n2 = b ? RSCache_ClientScriptEncodeForm(b, form, g_enc2, SCRATCH_SIZE) : 0;
        tally_bytes(
            &t, (const uint8_t*)archive->data, archive->data_size, g_enc1, n1, g_enc2, n2);

        /* Neither later container takes these bytes: the validating try refuses
         * them, so a loader that falls through the forms cannot misread one. */
        struct RSCache_ClientScript* other = RSCache_ClientScriptNewFromDecodeForm(
            id, (const uint8_t*)archive->data, archive->data_size, &clientscript_v1, true);
        RSCACHE_CHECK(other == NULL);
        RSCache_ClientScriptFree(other);
        other = RSCache_ClientScriptNewFromDecodeForm(
            id, (const uint8_t*)archive->data, archive->data_size, &clientscript_v2, true);
        RSCACHE_CHECK(other == NULL);
        RSCache_ClientScriptFree(other);
        /* And the launch form refuses what v1 writes for the same script: a
         * v1 script cannot be misread as a launch one either. */
        uint32_t nv1 = RSCache_ClientScriptEncodeForm(a, &clientscript_v1, g_enc2, SCRATCH_SIZE);
        RSCACHE_CHECK(nv1 > 0);
        other = RSCache_ClientScriptNewFromDecodeForm(id, g_enc2, (int)nv1, form, true);
        RSCACHE_CHECK(other == NULL);
        RSCache_ClientScriptFree(other);

        RSCache_ClientScriptFree(a);
        RSCache_ClientScriptFree(b);
        RSCache_Dat2DiskArchiveFree(archive);
    }
    printf("   %d string constants\n", strings);
    tally_report(&t);
    RSCACHE_CHECK(strings > 0);
}

/* --- container ------------------------------------------------------------- */

static void
test_reference_tables(void)
{
    RSCACHE_TEST_GROUP("reference tables (table 255)");
    int present = 0;
    for( int t = 0; t <= 15; t++ )
    {
        struct RSCache_ReferenceTable* table = g_disk->tables[t];
        RSCACHE_CHECK(table != NULL);
        if( !table )
            continue;
        present++;
        /* The launch build's JS5 is protocol 5/6 only, no whirlpool, no sizes. */
        RSCACHE_CHECK(table->format == 5 || table->format == 6);
        RSCACHE_CHECK_EQ(table->flags & ~1, 0);

        struct RSCache_Dat2DiskArchive* raw = RSCache_Dat2DiskArchiveNewReferenceTableLoad(g_disk, t);
        RSCACHE_CHECK(raw != NULL);
        if( !raw )
            continue;
        uint32_t n = RSCache_ReferenceTableEncode(table, g_enc1, SCRATCH_SIZE);
        RSCACHE_CHECK_EQ(n, raw->data_size);
        RSCACHE_CHECK(n == (uint32_t)raw->data_size && memcmp(g_enc1, raw->data, n) == 0);
        RSCache_Dat2DiskArchiveFree(raw);
    }
    printf("   %d tables, all byte-exact\n", present);
    /* No table past 15 exists in the launch cache. */
    RSCACHE_CHECK(g_disk->tables[16] == NULL);
}

static void
test_profile_resolution(void)
{
    RSCACHE_TEST_GROUP("profile resolution");
    struct RSCache named;
    RSCACHE_CHECK(RSCache_ProfileByName("osrs1", &named));
    struct RSCache stated = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 1, RSCACHE_QUIRK_NONE);
    RSCACHE_CHECK_EQ(named.game, RSCACHE_GAME_OLDSCHOOL);
    RSCACHE_CHECK_EQ(named.epoch, RSCACHE_EPOCH_DAT2);
    RSCACHE_CHECK_EQ(named.revision, 1);
    RSCACHE_CHECK(named.rev == &RSCACHE_REV_OSRS1);
    RSCACHE_CHECK(stated.rev == &RSCACHE_REV_OSRS1);
    RSCACHE_CHECK(RSCache_RevFor(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 1) == &RSCACHE_REV_OSRS1);

    /* The slots the launch build has its own form for ... */
    const struct RSCache_Rev* rev = RSCache_ProfileRev(&stated);
    RSCACHE_CHECK(rev->loc.loc == &loc_osrs_kronos_v1);
    RSCACHE_CHECK(rev->misc.component == &component_osrs_launch_v1);
    RSCACHE_CHECK(rev->misc.clientscript == &clientscript_launch_v1);
    RSCACHE_CHECK(rev->cs2.commands == &cs2_commands_launch_v1);
    RSCACHE_CHECK(rev->seq.seq == &seq_osrs_v1);
    /* ... and every later OldSchool layout change stays shut. */
    RSCACHE_CHECK(rev->gfx.font_metrics == &RSCACHE_FONT_METRICS_V1);
    RSCACHE_CHECK(rev->gfx.texture == &RSCACHE_TEXTURE_V1);
    RSCACHE_CHECK(rev->gfx.sprites == &RSCACHE_SPRITE_PACK_V1);
    RSCACHE_CHECK(rev->anim.frame == &RSCACHE_FRAME_V1);
    RSCACHE_CHECK(rev->anim.framemap == &RSCACHE_FRAMEMAP_V1);
    RSCACHE_CHECK(rev->npc.npc == &npc_osrs_v1);
    RSCACHE_CHECK(rev->obj.obj == &obj_osrs_v1);
    RSCACHE_CHECK(rev->misc.map_terrain == &map_terrain_v1);
    RSCACHE_CHECK(rev->misc.map_locs == &map_locs_xtea_v1);
    RSCACHE_CHECK(rev->model.models == &RSCACHE_MODEL_SET_OSRS_OB2);
}

int
main(int argc, char** argv)
{
    char path[1024];
    if( argc > 1 )
        snprintf(path, sizeof(path), "%s", argv[1]);
    else
        snprintf(path, sizeof(path), "%s/cache.osrs1", RSCACHE_TEST_REPO_ROOT);

    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("OldSchool rev-1 cache tests (%s)\n", path);
    test_profile_resolution();

    char probe[1100];
    snprintf(probe, sizeof(probe), "%s/main_file_cache.dat2", path);
    FILE* f = fopen(probe, "rb");
    if( !f )
    {
        printf("test_osrs1: SKIPPED — no cache at %s\n", path);
        return rscache_test_report("osrs1 (profile only)");
    }
    fclose(f);

    g_disk = RSCache_Dat2DiskNewFromDirectory(path);
    RSCACHE_CHECK(g_disk != NULL);
    if( !g_disk )
        return rscache_test_report("osrs1");
    RSCACHE_CHECK(RSCache_ProfileByName("osrs1", &g_profile));
    RSCache_Dat2DiskSetProfile(g_disk, &g_profile);

    test_reference_tables();
    test_configs();
    test_config_values();
    test_unread_config_groups();
    test_interfaces();
    test_models();
    test_animations();
    test_maps(path);
    test_sprites();
    test_textures();
    test_fonts();
    test_clientscripts();

    RSCache_Dat2DiskFree(g_disk);
    return rscache_test_report("osrs1");
}

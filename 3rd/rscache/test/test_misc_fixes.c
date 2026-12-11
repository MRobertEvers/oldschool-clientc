/*
 * Direct tests for the misc-area fixes (hitsplat, idk, flo, spotanim,
 * components, clientscripts, maps). The *_forms.c oracle tests hold the
 * forms to the pre-forms code with one EXEMPTION per fix; this file tests
 * each fix against what the code must do.
 *
 *   H1  Hitsplat Init reset only some fields: a reused record carried its
 *       recorded opcode order, text and variants into the next decode.
 *   H2  The hitsplat encoder ran strlen over a text with no NUL: refused.
 *   S1  idk FreeInplace asserted on NULL (a deallocator).
 *   S2  RS2 727 spotanims re-encoded in the OldSchool layout (u16 opcode 1,
 *       terrain dropped): spotanim_rs2_v1 now has its own encoder; an
 *       overlay stating an RS2 field is refused by the OldSchool encoder.
 *   C1  An IF1 inventory grid of baseWidth x baseHeight cells was allocated
 *       unchecked from data: a grid past 65536 cells rejects the component.
 *       The dat1 inventory grid (width x height) is bounded the same way.
 *   C3  dat1 revision tables named the dat2 component and spotanim forms;
 *       RS2 tables wrote a hand-built spotanim model with opcode 3.
 *   K1  A clientscript whose switch tables end short of the trailer length
 *       was accepted.
 *   M1  RSCache_MapTerrainNewFromArchive handed a NULL profile to
 *       RSCache_MapTerrainFlags (which asserts).
 *   Short terrain / locs streams and truncated underlays are refused (D1 for
 *   the map and flo decoders).
 *   S3  dat2 spotanim recolour / retexture lists past 16 pairs lost every pair
 *       after the 16th (fixed arrays): the lists are allocated to the count
 *       read, and every pair re-encodes.
 *   F1  overlay_rs2_v1 and underlay_rs2_v1 had no encoder, and their
 *       payload-free flags (overlay 8/10/12, underlay 4/5) were consumed and
 *       not stored: both now write every code back in the width it came in,
 *       through the ...EncodeProfile entry points. The OldSchool overlay
 *       encoder asserted on a texture past u8 instead of refusing it.
 */
#include "rscache_test.h"

#include "dat2disk.h"
#include "datatypes/clientscript.h"
#include "datatypes/dat1_config_component.h"
#include "datatypes/dat2_component.h"
#include "datatypes/dat2_config_flo.h"
#include "datatypes/dat2_config_hitsplat.h"
#include "datatypes/dat2_config_idk.h"
#include "datatypes/dat2_config_spotanim.h"
#include "datatypes/maps.h"
#include "forms/misc/clientscript_forms.h"
#include "forms/misc/component_jag_forms.h"
#include "forms/misc/flo_forms.h"
#include "forms/misc/spotanim_forms.h"
#include "rscache.h"
#include "rscache_alloc.h"
#include "rscache_presence.h"
#include "rscache_profile.h"
#include "revisions/revisions.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct RSCache
profile(const char* name)
{
    struct RSCache p;
    bool ok = RSCache_ProfileByName(name, &p);
    assert(ok);
    assert(p.rev);
    return p;
}

static void
test_h1_init_resets(void)
{
    RSCACHE_TEST_GROUP("H1: hitsplat Init resets the recorded order, text and variants");
    struct RSCache_Dat2ConfigHitsplat h;
    memset(&h, 0x5a, sizeof(h));
    h.id = 42;
    h.opcode_count = 3;
    h.variant_count = 2;
    strcpy(h.text, "stale");
    RSCache_Dat2ConfigHitsplatInit(&h);
    RSCACHE_CHECK_EQ(h.id, 42);
    RSCACHE_CHECK_EQ(h.opcode_count, 0);
    RSCACHE_CHECK_EQ(h.variant_count, 0);
    RSCACHE_CHECK_EQ(h.text[0], 0);
    RSCACHE_CHECK_EQ(h._consumed, 0);
    RSCACHE_CHECK_EQ(h.sprite_id, -1);
    RSCACHE_CHECK_EQ(h.duration, 70);
    for( int f = 0; f < RSCACHE_HITSPLAT_FIELD_COUNT; f++ )
        RSCACHE_CHECK(!RSCache_PresenceHas(&h.present, f));

    /* A record decoded into a reused one is the record, not a merge. */
    static const uint8_t k_rec[] = { 9, 0, 100, 0 }; /* duration 100 */
    memset(&h, 0x5a, sizeof(h));
    h.opcode_count = 5;
    RSCache_Dat2ConfigHitsplatInit(&h);
    RSCache_Dat2ConfigHitsplatDecodeInplace(&h, k_rec, sizeof(k_rec));
    RSCACHE_CHECK_EQ(h._consumed, (int)sizeof(k_rec));
    RSCACHE_CHECK_EQ(h.duration, 100);
    RSCACHE_CHECK_EQ(h.opcode_count, 1);
    uint8_t out[4096];
    uint32_t n = RSCache_Dat2ConfigHitsplatEncode(&h, out, sizeof(out));
    RSCACHE_CHECK_EQ(n, (uint32_t)sizeof(k_rec));
    RSCACHE_CHECK(n == sizeof(k_rec) && memcmp(out, k_rec, n) == 0);
}

static void
test_h2_text_without_nul(void)
{
    RSCACHE_TEST_GROUP("H2: a hitsplat text with no NUL is refused, not over-read");
    struct RSCache_Dat2ConfigHitsplat h;
    RSCache_Dat2ConfigHitsplatInit(&h);
    RSCache_PresenceSet(&h.present, RSCACHE_HITSPLAT_FIELD_TEXT);
    memset(h.text, 'A', sizeof(h.text));
    uint8_t* out = malloc(4096);
    assert(out);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigHitsplatEncode(&h, out, 4096), 0u);
    /* The same text, terminated, is written. */
    h.text[sizeof(h.text) - 1] = '\0';
    RSCACHE_CHECK(RSCache_Dat2ConfigHitsplatEncode(&h, out, 4096) > 0);
    free(out);
}

static void
test_s1_idk_free_null(void)
{
    RSCACHE_TEST_GROUP("S1: idk FreeInplace / Free accept NULL");
    RSCache_Dat2ConfigIdkFreeInplace(NULL);
    RSCache_Dat2ConfigIdkFree(NULL);
    RSCACHE_CHECK(true);
}

/* Encode with rs727, decode with rs727; true when every byte was read back. */
static bool
spotanim_rs727_roundtrip(
    const struct RSCache* rs727,
    const struct RSCache_Dat2ConfigSpotanim* in,
    struct RSCache_Dat2ConfigSpotanim* back,
    uint8_t* first_op)
{
    uint8_t out[256];
    uint32_t n = RSCache_Dat2ConfigSpotanimEncodeProfile(rs727, in, out, sizeof(out));
    if( n == 0 )
        return false;
    *first_op = out[0];
    RSCache_Dat2ConfigSpotanimDecodeInplaceProfile(back, rs727, out, (int)n);
    return back->_consumed == (int)n;
}

static void
test_s2_spotanim_rs2(void)
{
    RSCACHE_TEST_GROUP("S2: RS2 727 spotanims round-trip in their own layout");
    struct RSCache rs727 = profile("rs727");
    RSCACHE_CHECK(rs727.rev->misc.spotanim_encode == &spotanim_rs2_v1);

    /* A model past a u16 (BigSmart), an anim, and each terrain shape. */
    static const struct
    {
        int mode;
        int height;
        int opcode;
    } k_terrain[] = {
        { 0, -1, 0 },     /* no terrain */
        { 3, 8224, 9 },   /* 9 states both */
        { 2, 512, 14 },   /* u8 x 256 */
        { 3, 1000, 15 },  /* u16 */
        { 3, 100000, 16 }, /* i32 */
        { 1, -1, 11 },    /* mode only */
        { 4, 300, 12 },   /* mode after a height opcode */
        { 5, 70000, 13 },
    };
    for( int t = 0; t < (int)(sizeof(k_terrain) / sizeof(k_terrain[0])); t++ )
    {
        struct RSCache_Dat2ConfigSpotanim s;
        RSCache_Dat2ConfigSpotanimInit(&s);
        s.model = 70000;
        RSCache_PresenceSet(&s.present, RSCACHE_SPOTANIM_FIELD_MODEL);
        s.anim = 1234;
        RSCache_PresenceSet(&s.present, RSCACHE_SPOTANIM_FIELD_ANIM);
        s.resizeh = 200;
        RSCache_PresenceSet(&s.present, RSCACHE_SPOTANIM_FIELD_RESIZEH);
        if( k_terrain[t].opcode )
        {
            s.terrain_mode = k_terrain[t].mode;
            s.terrain_height = k_terrain[t].height;
            RSCache_PresenceSet(&s.present, RSCACHE_SPOTANIM_FIELD_TERRAIN);
        }
        struct RSCache_Dat2ConfigSpotanim back;
        uint8_t first = 0;
        bool ok = spotanim_rs727_roundtrip(&rs727, &s, &back, &first);
        RSCACHE_CHECK(ok);
        if( !ok )
            continue;
        RSCACHE_CHECK_EQ(first, 1); /* BigSmart model under opcode 1 */
        RSCACHE_CHECK_EQ(back.model, 70000);
        RSCACHE_CHECK_EQ(back.anim, 1234);
        RSCACHE_CHECK_EQ(back.resizeh, 200);
        RSCACHE_CHECK_EQ(back.terrain_mode, s.terrain_mode);
        RSCACHE_CHECK_EQ(back.terrain_height, s.terrain_height);
        if( k_terrain[t].opcode )
            RSCACHE_CHECK_EQ(back.terrain_opcode, k_terrain[t].opcode);
        RSCache_Dat2ConfigSpotanimFreeInplace(&back);
    }

    /* A name has no opcode in the 727 layout: refused, not dropped. */
    struct RSCache_Dat2ConfigSpotanim s;
    RSCache_Dat2ConfigSpotanimInit(&s);
    s.name = "named";
    RSCache_PresenceSet(&s.present, RSCACHE_SPOTANIM_FIELD_NAME);
    uint8_t out[256];
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigSpotanimEncodeProfile(&rs727, &s, out, sizeof(out)), 0u);
}

static void
test_s2_overlay_rs2_field(void)
{
    RSCACHE_TEST_GROUP("S2: the OldSchool overlay encoder refuses a record stating an RS2 field");
    struct RSCache_Dat2ConfigOverlay o;
    memset(&o, 0, sizeof(o));
    o.rgb_color = 0x112233;
    RSCache_PresenceSet(&o.present, RSCACHE_OVERLAY_FIELD_COLOUR);
    uint8_t out[256];
    RSCACHE_CHECK(RSCache_Dat2ConfigOverlayEncode(&o, out, sizeof(out)) > 0);
    o.rs2_water_colour = 0x445566;
    RSCache_PresenceSet(&o.present, RSCACHE_OVERLAY_FIELD_RS2_WATER_COLOUR);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigOverlayEncode(&o, out, sizeof(out)), 0u);
}

/* An IF1 type 2 (inventory) component of `w` x `h` cells: the 19-byte
 * header, then zeros (every flag clear, every string empty). */
static int
if1_inventory(
    uint8_t* out,
    int size,
    int w,
    int h)
{
    memset(out, 0, (size_t)size);
    out[0] = 2; /* type */
    out[8] = (uint8_t)(w >> 8);
    out[9] = (uint8_t)w;
    out[10] = (uint8_t)(h >> 8);
    out[11] = (uint8_t)h;
    out[13] = 0xff; /* layer: none */
    out[14] = 0xff;
    out[15] = 0xff; /* linked: none */
    out[16] = 0xff;
    return size;
}

static void
test_c1_if1_grid(void)
{
    RSCACHE_TEST_GROUP("C1: an IF1 inventory grid past 65536 cells rejects the component");
    struct RSCache_Dat2ComponentDecodeRev rev = RSCache_Dat2ComponentDecodeRevOsrs(239);
    uint8_t rec[256];
    int n = if1_inventory(rec, sizeof(rec), 9, 24);
    struct RSCache_Dat2Component* c = RSCache_Dat2ComponentNewDecode(rec, n, 0x10000, rev);
    RSCACHE_CHECK(c != NULL);
    if( c )
    {
        RSCACHE_CHECK_EQ(c->baseWidth, 9);
        RSCACHE_CHECK_EQ(c->baseHeight, 24);
        RSCACHE_CHECK(c->objTypes != NULL);
        RSCache_Dat2ComponentFree(c);
        RSCACHE_FREE(c);
    }
    n = if1_inventory(rec, sizeof(rec), 256, 256); /* 65536: the cap */
    c = RSCache_Dat2ComponentNewDecode(rec, n, 0x10000, rev);
    RSCACHE_CHECK(c != NULL);
    RSCache_Dat2ComponentFree(c);
    RSCACHE_FREE(c);
    n = if1_inventory(rec, sizeof(rec), 257, 256);
    RSCACHE_CHECK(RSCache_Dat2ComponentNewDecode(rec, n, 0x10000, rev) == NULL);
    n = if1_inventory(rec, sizeof(rec), 65535, 65535);
    RSCACHE_CHECK(RSCache_Dat2ComponentNewDecode(rec, n, 0x10000, rev) == NULL);
}

/* A dat1 (jag v2) INV body of `w` x `h`: zeros through the inventory
 * slots (no overlayer, comparators, scripts or slot graphics), then empty
 * strings. */
static int
dat1_inventory(
    uint8_t* out,
    int size,
    int w,
    int h)
{
    memset(out, 0, (size_t)size);
    memset(out + 38, '\n', (size_t)size - 38);
    out[0] = RSCACHE_DAT1_COMPONENT_TYPE_INV;
    out[4] = (uint8_t)(w >> 8);
    out[5] = (uint8_t)w;
    out[6] = (uint8_t)(h >> 8);
    out[7] = (uint8_t)h;
    return size;
}

static void
test_c1_dat1_grid(void)
{
    RSCACHE_TEST_GROUP("C1 (dat1): an inventory past the cell cap is a damaged record");
    uint8_t rec[256];
    struct RSCache_Dat1ComponentView v;
    int n = dat1_inventory(rec, sizeof(rec), 4, 7);
    RSCACHE_CHECK(RSCache_Dat1ComponentViewRead(&v, rec, n, 0, 1, 0, &component_jag_v2) > 0);
    RSCACHE_CHECK_EQ(v.width, 4);
    n = dat1_inventory(rec, sizeof(rec), 65535, 65535);
    RSCACHE_CHECK_EQ(RSCache_Dat1ComponentViewRead(&v, rec, n, 0, 1, 0, &component_jag_v2), -1);
}

static void
test_c3_slots(void)
{
    RSCACHE_TEST_GROUP("C3: each table names its own component / spotanim layout");
    struct RSCache lc254 = profile("lc254");
    RSCACHE_CHECK(lc254.rev->misc.component == NULL);
    RSCACHE_CHECK(lc254.rev->misc.spotanim == NULL);
    RSCACHE_CHECK(lc254.rev->misc.spotanim_encode == NULL);
    RSCACHE_CHECK(lc254.rev->misc.component_jag != NULL);

    struct RSCache rs643 = profile("rs643");
    RSCACHE_CHECK(rs643.rev->misc.spotanim_encode == &spotanim_osrs_v1);

    /* A hand-built model id on RS2 643 goes under opcode 1, its layout's. */
    struct RSCache_Dat2ConfigSpotanim s;
    RSCache_Dat2ConfigSpotanimInit(&s);
    s.model = 100;
    RSCache_PresenceSet(&s.present, RSCACHE_SPOTANIM_FIELD_MODEL);
    uint8_t out[64];
    uint32_t n = RSCache_Dat2ConfigSpotanimEncodeProfile(&rs643, &s, out, sizeof(out));
    RSCACHE_CHECK_EQ(n, 4u);
    RSCACHE_CHECK_EQ(out[0], 1);
}

/* A clientscript of one op (push constant int 7) and no switch tables,
 * trailer `form`, plus
 * `junk` bytes after the switch count (counted in the trailer length). */
static int
script_bytes(
    uint8_t* out,
    const struct RSCache_ClientScriptForm* form,
    int junk)
{
    int counts = form->footer_size - 2; /* u32 op count + u16s */
    int n = 0;
    out[n++] = 0; /* empty signature */
    out[n++] = 0; /* opcode 0: push constant int */
    out[n++] = 0;
    out[n++] = 0;
    out[n++] = 0;
    out[n++] = 0;
    out[n++] = 7;
    for( int i = 0; i < counts; i++ )
        out[n++] = i == 3 ? 1 : 0; /* u32 op count 1, every other count 0 */
    out[n++] = 0; /* switch count */
    for( int i = 0; i < junk; i++ )
        out[n++] = 0x77;
    int trailer_len = 1 + junk;
    out[n++] = (uint8_t)(trailer_len >> 8);
    out[n++] = (uint8_t)trailer_len;
    return n;
}

static bool
script_decodes(
    const uint8_t* data,
    int size,
    const struct RSCache_ClientScriptForm* form)
{
    struct RSCache_ClientScript* s = RSCache_ClientScriptNewFromDecodeForm(1, data, size, form, true);
    RSCache_ClientScriptFree(s);
    return s != NULL;
}

static void
test_k1_trailer_exact(void)
{
    RSCACHE_TEST_GROUP("K1: a clientscript trailer is consumed exactly");
    uint8_t buf[64];
    int n1 = script_bytes(buf, &clientscript_v1, 0);
    RSCACHE_CHECK(script_decodes(buf, n1, &clientscript_v1));
    RSCACHE_CHECK(!script_decodes(buf, n1, &clientscript_v2));
    int n2 = script_bytes(buf, &clientscript_v2, 0);
    RSCACHE_CHECK(script_decodes(buf, n2, &clientscript_v2));
    RSCACHE_CHECK(!script_decodes(buf, n2, &clientscript_v1));
    for( int junk = 1; junk <= 4; junk++ )
    {
        n1 = script_bytes(buf, &clientscript_v1, junk);
        RSCACHE_CHECK(!script_decodes(buf, n1, &clientscript_v1));
        n2 = script_bytes(buf, &clientscript_v2, junk);
        RSCACHE_CHECK(!script_decodes(buf, n2, &clientscript_v2));
    }
}

static void
test_m1_terrain_legacy_entry(void)
{
    RSCACHE_TEST_GROUP("M1: the profile-less terrain entry point decodes (u16 width)");
    /* 4 x 64 x 64 empty tiles: a u16 terminator each. */
    int size = 4 * 64 * 64 * 2;
    char* data = calloc((size_t)size, 1);
    assert(data);
    struct RSCache_Dat2DiskArchive archive;
    memset(&archive, 0, sizeof(archive));
    archive.data = data;
    archive.data_size = size;
    archive.file_count = 1;
    struct RSCache_MapTerrain* t = RSCache_MapTerrainNewFromArchive(&archive, 50, 50);
    RSCACHE_CHECK(t != NULL);
    RSCache_MapTerrainFree(t);
    /* One byte short of the last terminator: refused. */
    archive.data_size = size - 1;
    RSCACHE_CHECK(RSCache_MapTerrainNewFromArchive(&archive, 50, 50) == NULL);
    free(data);
}

static void
test_short_map_streams(void)
{
    RSCACHE_TEST_GROUP("maps: terrain and loc streams that run out are refused");
    /* The 3-byte terrain square m98_199 of OldSchool 233+. */
    char terrain[3] = { 0, 0, 0 };
    RSCACHE_CHECK(RSCache_MapTerrainNewDecode(terrain, 3, 98, 199) == NULL);
    /* A loc id delta, a position, and then nothing. */
    char locs[3] = { (char)0xb9, (char)0x99, 0x39 };
    RSCACHE_CHECK(RSCache_MapLocsNewDecode(locs, 3) == NULL);
    /* Empty input is a square with no locs. */
    struct RSCache_MapLocs* none = RSCache_MapLocsNewDecode(locs, 0);
    RSCACHE_CHECK(none != NULL);
    RSCache_MapLocsFree(none);
}

static void
test_underlay_truncated(void)
{
    RSCACHE_TEST_GROUP("flo: an underlay that runs out reports 0 bytes consumed");
    struct RSCache osrs = profile("osrs239");
    char rec[] = { 1, 0x11, 0x22, 0x33, 0 };
    struct RSCache_Dat2ConfigUnderlay u;
    memset(&u, 0, sizeof(u));
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigUnderlayDecodeInplaceProfile(&osrs, &u, rec, 5), 5);
    RSCACHE_CHECK_EQ(u.rgb_color, 0x112233);
    for( int len = 1; len < 5; len++ )
    {
        memset(&u, 0, sizeof(u));
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigUnderlayDecodeInplaceProfile(&osrs, &u, rec, len), 0);
    }
}

/* Decode `rec` with `p`'s overlay form and re-encode it: byte-identical. */
static void
overlay_rs2_identity(
    const struct RSCache* p,
    const uint8_t* rec,
    int size)
{
    struct RSCache_Dat2ConfigOverlay o;
    memset(&o, 0, sizeof(o));
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigOverlayDecodeInplaceProfile(p, &o, (char*)rec, size), size);
    uint8_t out[256];
    assert(RSCache_Dat2ConfigOverlayEncodeBound(&o) <= sizeof(out));
    uint32_t written = RSCache_Dat2ConfigOverlayEncodeProfile(p, &o, out, sizeof(out));
    RSCACHE_CHECK_EQ(written, (uint32_t)size);
    RSCACHE_CHECK(written == (uint32_t)size && memcmp(out, rec, (size_t)size) == 0);
    /* Every cut short of the terminator is refused whole. */
    for( int len = 1; len < size; len++ )
    {
        struct RSCache_Dat2ConfigOverlay t;
        memset(&t, 0, sizeof(t));
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigOverlayDecodeInplaceProfile(p, &t, (char*)rec, len), 0);
        RSCache_Dat2ConfigOverlayFreeInplace(&t);
    }
    RSCache_Dat2ConfigOverlayFreeInplace(&o);
}

static void
test_f1_flo_rs2_encoders(void)
{
    RSCACHE_TEST_GROUP("F1: RS2 overlays and underlays re-encode byte for byte");
    struct RSCache rs643 = profile("rs643");
    struct RSCache osrs = profile("osrs239");
    RSCACHE_CHECK(rs643.rev->misc.overlay == &overlay_rs2_v1);
    RSCACHE_CHECK(rs643.rev->misc.underlay == &underlay_rs2_v1);

    /* Every RS2 overlay code, in the encoder's order; the texture under 3. */
    static const uint8_t k_every[] = {
        1,  0x11, 0x22, 0x33, /* colour */
        3,  0x01, 0x23,       /* u16 texture */
        5,                    /* show underlay */
        7,  0x44, 0x55, 0x66, /* blend colour */
        8,                    /* flag */
        9,  0x02, 0x00,       /* scale 512 << 2 */
        10,                   /* flag */
        11, 0x7B,             /* opcode 11 */
        12,                   /* flag */
        13, 0x77, 0x88, 0x99, /* water colour */
        14, 0x05,             /* water scale 5 << 2 */
        15, 0x03, 0x21,       /* secondary texture */
        16, 0x40,             /* water intensity */
        0,
    };
    overlay_rs2_identity(&rs643, k_every, (int)sizeof(k_every));
    /* The texture under 2 (u8) stays u8; under 3 a u8-sized value and none
     * (65535) stay u16. */
    static const uint8_t k_u8[] = { 2, 0x2A, 0 };
    static const uint8_t k_u16_small[] = { 3, 0x00, 0x2A, 0 };
    static const uint8_t k_u16_none[] = { 3, 0xFF, 0xFF, 15, 0xFF, 0xFF, 0 };
    static const uint8_t k_flags[] = { 8, 10, 12, 0 };
    overlay_rs2_identity(&rs643, k_u8, (int)sizeof(k_u8));
    overlay_rs2_identity(&rs643, k_u16_small, (int)sizeof(k_u16_small));
    overlay_rs2_identity(&rs643, k_u16_none, (int)sizeof(k_u16_none));
    overlay_rs2_identity(&rs643, k_flags, (int)sizeof(k_flags));

    /* What the RS2 layout cannot carry is refused, not written wrong. */
    uint8_t out[256];
    struct RSCache_Dat2ConfigOverlay o;
    memset(&o, 0, sizeof(o));
    o.texture = 65535; /* would read back as none */
    RSCache_PresenceSet(&o.present, RSCACHE_OVERLAY_FIELD_TEXTURE);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigOverlayEncodeProfile(&rs643, &o, out, sizeof(out)), 0u);
    o.texture = 300; /* past u8: written under 3 */
    uint32_t n = RSCache_Dat2ConfigOverlayEncodeProfile(&rs643, &o, out, sizeof(out));
    RSCACHE_CHECK_EQ(n, 4u);
    RSCACHE_CHECK_EQ(out[0], 3);
    memset(&o, 0, sizeof(o));
    o.rs2_scale = 6; /* not a multiple of 4 */
    RSCache_PresenceSet(&o.present, RSCACHE_OVERLAY_FIELD_RS2_SCALE);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigOverlayEncodeProfile(&rs643, &o, out, sizeof(out)), 0u);
    memset(&o, 0, sizeof(o));
    RSCache_PresenceSet(&o.present, RSCACHE_OVERLAY_FIELD_FLOTYPE); /* OldSchool-only */
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigOverlayEncodeProfile(&rs643, &o, out, sizeof(out)), 0u);

    /* The OldSchool encoder: an RS2 flag is refused; a texture past u8 is
     * refused rather than asserted on. */
    memset(&o, 0, sizeof(o));
    RSCache_PresenceSet(&o.present, RSCACHE_OVERLAY_FIELD_RS2_FLAG_10);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigOverlayEncode(&o, out, sizeof(out)), 0u);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigOverlayEncodeProfile(&osrs, &o, out, sizeof(out)), 0u);
    memset(&o, 0, sizeof(o));
    o.texture = 300;
    RSCache_PresenceSet(&o.present, RSCACHE_OVERLAY_FIELD_TEXTURE);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigOverlayEncode(&o, out, sizeof(out)), 0u);

    /* Underlay: every RS2 code, in order. */
    static const uint8_t k_under[] = { 1, 0x11, 0x22, 0x33, 2, 0x01, 0x02, 3, 0x00, 0x80, 4, 5, 0 };
    struct RSCache_Dat2ConfigUnderlay u;
    memset(&u, 0, sizeof(u));
    RSCache_Dat2ConfigUnderlayDecodeInplaceProfile(&rs643, &u, (char*)k_under, (int)sizeof(k_under));
    RSCACHE_CHECK(RSCache_PresenceHas(&u.present, RSCACHE_UNDERLAY_FIELD_RS2_FLAG_4));
    RSCACHE_CHECK(RSCache_PresenceHas(&u.present, RSCACHE_UNDERLAY_FIELD_RS2_FLAG_5));
    n = RSCache_Dat2ConfigUnderlayEncodeProfile(&rs643, &u, out, sizeof(out));
    RSCACHE_CHECK_EQ(n, (uint32_t)sizeof(k_under));
    RSCACHE_CHECK(n == sizeof(k_under) && memcmp(out, k_under, sizeof(k_under)) == 0);
    static const uint8_t k_under_none[] = { 2, 0xFF, 0xFF, 0 };
    memset(&u, 0, sizeof(u));
    RSCache_Dat2ConfigUnderlayDecodeInplaceProfile(&rs643, &u, (char*)k_under_none, (int)sizeof(k_under_none));
    RSCACHE_CHECK_EQ(u.rs2_texture, -1);
    n = RSCache_Dat2ConfigUnderlayEncodeProfile(&rs643, &u, out, sizeof(out));
    RSCACHE_CHECK(n == sizeof(k_under_none) && memcmp(out, k_under_none, sizeof(k_under_none)) == 0);
    u.rs2_scale = 10;
    RSCache_PresenceSet(&u.present, RSCACHE_UNDERLAY_FIELD_RS2_SCALE);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigUnderlayEncodeProfile(&rs643, &u, out, sizeof(out)), 0u);
    memset(&u, 0, sizeof(u));
    u.rs2_texture = 65535;
    RSCache_PresenceSet(&u.present, RSCACHE_UNDERLAY_FIELD_RS2_TEXTURE);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigUnderlayEncodeProfile(&rs643, &u, out, sizeof(out)), 0u);
}

/* A spotanim stating `recol` recolour and `retex` retexture pairs, the pair
 * values distinct per position. */
static int
spotanim_lists_record(
    uint8_t* out,
    int recol,
    int retex)
{
    int n = 0;
    out[n++] = 1; /* model 0x0102 */
    out[n++] = 0x01;
    out[n++] = 0x02;
    out[n++] = 40;
    out[n++] = (uint8_t)recol;
    for( int i = 0; i < recol; i++ )
    {
        out[n++] = 0x10;
        out[n++] = (uint8_t)i;
        out[n++] = 0x20;
        out[n++] = (uint8_t)i;
    }
    out[n++] = 41;
    out[n++] = (uint8_t)retex;
    for( int i = 0; i < retex; i++ )
    {
        out[n++] = 0x30;
        out[n++] = (uint8_t)i;
        out[n++] = 0x40;
        out[n++] = (uint8_t)i;
    }
    out[n++] = 0;
    return n;
}

static void
test_s3_spotanim_long_lists(void)
{
    RSCACHE_TEST_GROUP("S3: a spotanim colour list past 16 pairs is carried whole and re-encodes");
    static const char* const k_profiles[] = { "osrs184", "osrs239", "osrs243", "rs727" };
    static const int k_counts[][2] = { { 0, 0 }, { 16, 17 }, { 20, 3 }, { 255, 255 } };
    for( size_t p = 0; p < sizeof(k_profiles) / sizeof(k_profiles[0]); p++ )
    {
        struct RSCache prof = profile(k_profiles[p]);
        for( size_t c = 0; c < sizeof(k_counts) / sizeof(k_counts[0]); c++ )
        {
            int recol = k_counts[c][0];
            int retex = k_counts[c][1];
            uint8_t* rec = malloc(8 + 4 * 255 * 2 + 8);
            assert(rec);
            int size = spotanim_lists_record(rec, recol, retex);

            struct RSCache_Dat2ConfigSpotanim s;
            RSCache_Dat2ConfigSpotanimDecodeInplaceProfile(&s, &prof, rec, size);
            RSCACHE_CHECK_EQ(s._consumed, size);
            RSCACHE_CHECK_EQ(s.recol_count, recol);
            RSCACHE_CHECK_EQ(s.retex_count, retex);
            bool pairs_ok = true;
            for( int i = 0; i < s.recol_count && i < recol; i++ )
                pairs_ok = pairs_ok && s.recol_s[i] == (0x1000 | i) && s.recol_d[i] == (0x2000 | i);
            for( int i = 0; i < s.retex_count && i < retex; i++ )
                pairs_ok = pairs_ok && s.retex_s[i] == (0x3000 | i) && s.retex_d[i] == (0x4000 | i);
            RSCACHE_CHECK(pairs_ok);

            /* Every pair is written back, in the stream's own order. */
            uint32_t bound = RSCache_Dat2ConfigSpotanimEncodeBound(&s);
            RSCACHE_CHECK(bound >= (uint32_t)size);
            uint8_t* out = malloc(bound);
            assert(out);
            uint32_t n = RSCache_Dat2ConfigSpotanimEncodeProfile(&prof, &s, out, bound);
            RSCACHE_CHECK_EQ(n, (uint32_t)size);
            RSCACHE_CHECK(n == (uint32_t)size && memcmp(out, rec, n) == 0);
            free(out);
            RSCache_Dat2ConfigSpotanimFreeInplace(&s);
            free(rec);
        }
    }

    /* A repeated list replaces the earlier one (last wins), whatever its
     * length. */
    static const uint8_t k_twice[] = { 40, 2, 0, 1, 0, 2, 0, 3, 0, 4, 40, 1, 0, 9, 0, 8, 0 };
    struct RSCache_Dat2ConfigSpotanim s;
    RSCache_Dat2ConfigSpotanimDecodeInplace(&s, k_twice, (int)sizeof(k_twice));
    RSCACHE_CHECK_EQ(s._consumed, (int)sizeof(k_twice));
    RSCACHE_CHECK_EQ(s.recol_count, 1);
    RSCACHE_CHECK(s.recol_count == 1 && s.recol_s[0] == 9 && s.recol_d[0] == 8);
    RSCache_Dat2ConfigSpotanimFreeInplace(&s);

    /* A list cut short is a truncated record. */
    uint8_t rec[64];
    int size = spotanim_lists_record(rec, 5, 0);
    RSCache_Dat2ConfigSpotanimDecodeInplace(&s, rec, 12);
    RSCACHE_CHECK_EQ(s._consumed, 0);
    RSCache_Dat2ConfigSpotanimFreeInplace(&s);
    (void)size;
}

int
main(void)
{
    test_h1_init_resets();
    test_h2_text_without_nul();
    test_s1_idk_free_null();
    test_s2_spotanim_rs2();
    test_s2_overlay_rs2_field();
    test_c1_if1_grid();
    test_c1_dat1_grid();
    test_c3_slots();
    test_k1_trailer_exact();
    test_m1_terrain_legacy_entry();
    test_short_map_streams();
    test_underlay_truncated();
    test_s3_spotanim_long_lists();
    test_f1_flo_rs2_encoders();

    if( rscache_test_failures )
    {
        printf("misc-fixes: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("misc-fixes: %d checks passed\n", rscache_test_checks);
    return 0;
}

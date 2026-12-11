/*
 * Direct tests for the gfx fixes (sprites, textures, procedural textures).
 * test_gfx_forms.c holds the forms to the pre-forms code with one EXEMPTION
 * per fix; this file tests each fix against what the code must do.
 *
 *   G1  RSCache_Dat2SpriteGetPixels took no palette length and indexed past
 *       the palette for an index the data put past it: now NULL.
 *   G2  The OldSchool 232+ alpha rule (sprite_pack_v2) is the profile's form;
 *       callers holding a profile decode through it. Tested here at the entry
 *       point they now use: the same pack differs between osrs230 and osrs239.
 *   G3  A repeated rasterizer field 0 leaked the earlier shapes.
 *   G4  A texture_v1 record of zero sprites allocated with malloc(0).
 *   F4  A texture record shorter than its layout decoded as zeros: now NULL.
 *   G5  A sprite pack re-encodes byte-exact: the flags byte, a stored alpha
 *       plane the v2 rule rewrote, and palette entries stored as 0 are kept.
 *   G6  A truncated sprite pack decoded with zeros, and a header's crop size
 *       sized the planes before any byte was checked: now NULL.
 *   G7  A procedural texture program or materials table cut short decoded
 *       with zeros for what was missing and was returned complete: a read
 *       past the end (the buffer's short-read latch) is now NULL.
 *   G8  Font metrics had no encoder, and font_metrics_v2 dropped its two
 *       reserved and four vertical-metric bytes: both are kept and both
 *       layouts write back byte for byte.
 *   G9  texture_v1 dropped the run of count-1 bytes after the sprite types
 *       (the client ignores it) and re-encoded zeros there: it is kept, and a
 *       multi-sprite record writes back byte for byte.
 */
#include "rscache_test.h"

#include "datatypes/dat2_font_metrics.h"
#include "datatypes/dat2_proctexture.h"
#include "datatypes/dat2_sprites.h"
#include "datatypes/dat2_texture.h"
#include "forms/gfx/gfx_forms.h"
#include "rscache.h"
#include "rscache_alloc.h"
#include "rscache_profile.h"
#include "rscache_rev.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- a counting allocator (G3, G4) ----------------------------------------- */

static long g_live = 0;
static long g_allocs = 0;

static void*
count_malloc(
    size_t size,
    void* user)
{
    (void)user;
    void* p = malloc(size);
    if( p )
    {
        g_live++;
        g_allocs++;
    }
    return p;
}

static void*
count_calloc(
    size_t count,
    size_t size,
    void* user)
{
    (void)user;
    void* p = calloc(count, size);
    if( p )
    {
        g_live++;
        g_allocs++;
    }
    return p;
}

static void*
count_realloc(
    void* ptr,
    size_t size,
    void* user)
{
    (void)user;
    void* p = realloc(ptr, size);
    if( p && !ptr )
    {
        g_live++;
        g_allocs++;
    }
    return p;
}

static void
count_free(
    void* ptr,
    void* user)
{
    (void)user;
    if( ptr )
        g_live--;
    free(ptr);
}

/* ---- a one-sprite pack ------------------------------------------------------ */

struct Pack
{
    uint8_t bytes[512];
    int size;
};

static void
put2(
    struct Pack* p,
    int v)
{
    p->bytes[p->size++] = (uint8_t)(v >> 8);
    p->bytes[p->size++] = (uint8_t)v;
}

/* One sprite of w x h, stored with `flags`, `idx` row-major (the bytes are
 * laid out vertically when FLAG_VERTICAL), `alpha` when FLAG_ALPHA; `colours`
 * are palette entries 1.. (entry 0 is transparent and not stored). */
static void
pack_build(
    struct Pack* p,
    int w,
    int h,
    int flags,
    const uint8_t* idx,
    const uint8_t* alpha,
    const int* colours,
    int colour_count)
{
    p->size = 0;
    p->bytes[p->size++] = (uint8_t)flags;
    for( int plane = 0; plane < ((flags & FLAG_ALPHA) ? 2 : 1); plane++ )
    {
        const uint8_t* src = plane ? alpha : idx;
        if( flags & FLAG_VERTICAL )
        {
            for( int x = 0; x < w; x++ )
                for( int y = 0; y < h; y++ )
                    p->bytes[p->size++] = src[y * w + x];
        }
        else
        {
            for( int i = 0; i < w * h; i++ )
                p->bytes[p->size++] = src[i];
        }
    }
    for( int i = 0; i < colour_count; i++ )
    {
        p->bytes[p->size++] = (uint8_t)(colours[i] >> 16);
        p->bytes[p->size++] = (uint8_t)(colours[i] >> 8);
        p->bytes[p->size++] = (uint8_t)colours[i];
    }
    put2(p, w);
    put2(p, h);
    p->bytes[p->size++] = (uint8_t)colour_count;
    put2(p, 0); /* offset x */
    put2(p, 0); /* offset y */
    put2(p, w); /* crop width */
    put2(p, h); /* crop height */
    put2(p, 1); /* count */
}

static bool
reencodes_exact(
    const struct Pack* p,
    const struct RSCache_SpritePackForm* form)
{
    struct RSCache_Dat2SpritePack* pack =
        RSCache_Dat2SpritePackNewDecodeForm(form, p->bytes, p->size, RSCACHE_SPRITELOAD_FLAG_NONE);
    if( !pack )
        return false;
    uint32_t bound = RSCache_Dat2SpritePackEncodeBound(pack);
    uint8_t* out = malloc(bound);
    assert(out);
    uint32_t n = RSCache_Dat2SpritePackEncode(pack, out, bound);
    bool same = n == (uint32_t)p->size && memcmp(out, p->bytes, n) == 0;
    if( !same )
    {
        printf("   %s: %u bytes back for %d:", form->name, n, p->size);
        for( uint32_t i = 0; i < n; i++ )
            printf(" %02x", out[i]);
        printf("\n");
    }
    free(out);
    RSCache_Dat2SpritePackFree(pack);
    return same;
}

static void
test_g1_palette_bound(void)
{
    RSCACHE_TEST_GROUP("G1: GetPixels refuses an index past the palette");
    struct Pack p;
    const uint8_t idx[2] = { 1, 5 };
    const int colours[1] = { 0x112233 };
    pack_build(&p, 2, 1, 0, idx, NULL, colours, 1);
    struct RSCache_Dat2SpritePack* pack =
        RSCache_Dat2SpritePackNewDecode(p.bytes, p.size, RSCACHE_SPRITELOAD_FLAG_NONE);
    RSCACHE_CHECK(pack != NULL);
    RSCACHE_CHECK_EQ(pack->palette_length, 2);
    int* px = RSCache_Dat2SpriteGetPixels(&pack->sprites[0], pack->palette, pack->palette_length, 0);
    RSCACHE_CHECK(px == NULL);
    RSCache_Dat2SpritePixelsFree(px);
    RSCache_Dat2SpritePackFree(pack);

    /* In range: the pixels. */
    const uint8_t ok[2] = { 1, 0 };
    pack_build(&p, 2, 1, 0, ok, NULL, colours, 1);
    pack = RSCache_Dat2SpritePackNewDecode(p.bytes, p.size, RSCACHE_SPRITELOAD_FLAG_NONE);
    px = RSCache_Dat2SpriteGetPixels(&pack->sprites[0], pack->palette, pack->palette_length, 0);
    RSCACHE_CHECK(px != NULL);
    if( px )
        RSCACHE_CHECK_EQ(px[0] & 0xFFFFFF, 0x112233);
    RSCache_Dat2SpritePixelsFree(px);
    RSCache_Dat2SpritePackFree(pack);
}

static void
test_g2_profile_alpha(void)
{
    RSCACHE_TEST_GROUP("G2: the profile's form decides the alpha rule (230: stored, 239: index != 0 opaque)");
    struct Pack p;
    const uint8_t idx[2] = { 1, 0 };
    const uint8_t alpha[2] = { 0x40, 0x00 };
    const int colours[1] = { 0x445566 };
    pack_build(&p, 2, 1, FLAG_ALPHA, idx, alpha, colours, 1);
    struct RSCache osrs230;
    struct RSCache osrs239;
    RSCACHE_CHECK(RSCache_ProfileByName("osrs230", &osrs230));
    RSCACHE_CHECK(RSCache_ProfileByName("osrs239", &osrs239));
    struct RSCache_Dat2SpritePack* a =
        RSCache_Dat2SpritePackNewDecodeProfile(&osrs230, p.bytes, p.size, RSCACHE_SPRITELOAD_FLAG_NONE);
    struct RSCache_Dat2SpritePack* b =
        RSCache_Dat2SpritePackNewDecodeProfile(&osrs239, p.bytes, p.size, RSCACHE_SPRITELOAD_FLAG_NONE);
    RSCACHE_CHECK(a && b);
    if( a && b )
    {
        RSCACHE_CHECK_EQ(a->sprites[0].pixel_alphas[0], 0x40);
        RSCACHE_CHECK_EQ(b->sprites[0].pixel_alphas[0], 0xFF);
    }
    RSCache_Dat2SpritePackFree(a);
    RSCache_Dat2SpritePackFree(b);
}

static void
test_g5_exact(void)
{
    RSCACHE_TEST_GROUP("G5: a pack re-encodes byte-exact (flags byte, rewritten alphas, zero palette)");
    struct Pack p;
    const uint8_t idx[6] = { 1, 2, 0, 2, 1, 1 };
    const uint8_t alpha[6] = { 0x10, 0xFF, 0x00, 0x80, 0xFF, 0x20 };
    const int colours[2] = { 0x010203, 0x0A0B0C };

    /* Vertical, no alpha: the encoder used to pick row-major itself. */
    pack_build(&p, 3, 2, FLAG_VERTICAL, idx, NULL, colours, 2);
    RSCACHE_CHECK(reencodes_exact(&p, &RSCACHE_SPRITE_PACK_V1));
    /* A flags byte with an alpha plane that index != 0 would derive anyway. */
    const uint8_t derived[6] = { 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF };
    pack_build(&p, 3, 2, FLAG_ALPHA, idx, derived, colours, 2);
    RSCACHE_CHECK(reencodes_exact(&p, &RSCACHE_SPRITE_PACK_V1));
    /* Soft alphas: v1 keeps them; v2 rewrites them to a mask, and the pack
     * still re-encodes as it was stored. */
    pack_build(&p, 3, 2, FLAG_ALPHA | FLAG_VERTICAL, idx, alpha, colours, 2);
    RSCACHE_CHECK(reencodes_exact(&p, &RSCACHE_SPRITE_PACK_V1));
    RSCACHE_CHECK(reencodes_exact(&p, &RSCACHE_SPRITE_PACK_V2));
    /* A palette entry stored as 0 (read as 1). */
    const int zero[2] = { 0x000000, 0x0A0B0C };
    pack_build(&p, 3, 2, 0, idx, NULL, zero, 2);
    RSCACHE_CHECK(reencodes_exact(&p, &RSCACHE_SPRITE_PACK_V1));
}

static void
test_g6_truncated(void)
{
    RSCACHE_TEST_GROUP("G6: a truncated or oversized sprite pack is refused");
    struct Pack p;
    /* idx[3] = 3 so that, cut to start there, its flags byte states a plane
     * the bytes do not hold (a cut that starts on a byte with no plane bit
     * and leaves exactly its pixels is a valid, different pack). */
    const uint8_t idx[4] = { 1, 1, 1, 3 };
    const uint8_t alpha[4] = { 0x10, 0x20, 0x30, 0x40 };
    const int colours[1] = { 0x123456 };
    pack_build(&p, 2, 2, FLAG_ALPHA, idx, alpha, colours, 1);
    struct RSCache_Dat2SpritePack* pack =
        RSCache_Dat2SpritePackNewDecode(p.bytes, p.size, RSCACHE_SPRITELOAD_FLAG_NONE);
    RSCACHE_CHECK(pack != NULL);
    RSCache_Dat2SpritePackFree(pack);

    /* The header alone (its last 15 bytes): the palette it states, and the
     * sprite's flags byte and planes, lie before the start of the bytes. */
    struct Pack header;
    header.size = 15;
    memcpy(header.bytes, p.bytes + p.size - 15, 15);
    pack = RSCache_Dat2SpritePackNewDecode(header.bytes, header.size, RSCACHE_SPRITELOAD_FLAG_NONE);
    RSCACHE_CHECK(pack == NULL);
    RSCache_Dat2SpritePackFree(pack);

    /* Every proper suffix-cut of the whole pack: the trailer is found from
     * the end, so cutting the start is what truncates it. */
    for( int drop = 1; drop < p.size - 7; drop++ )
    {
        pack = RSCache_Dat2SpritePackNewDecode(
            p.bytes + drop, p.size - drop, RSCACHE_SPRITELOAD_FLAG_NONE);
        /* With `drop` bytes gone the planes no longer end where the palette
         * starts (or run past the end); the decode must not read them as
         * zeros or from the palette. */
        RSCACHE_CHECK(pack == NULL);
        RSCache_Dat2SpritePackFree(pack);
    }

    /* A header naming a 65535 x 65535 sprite in a 20-byte pack. */
    struct Pack big;
    pack_build(&big, 1, 1, 0, idx, NULL, colours, 1);
    big.bytes[big.size - 6] = 0xFF;
    big.bytes[big.size - 5] = 0xFF;
    big.bytes[big.size - 4] = 0x7F;
    big.bytes[big.size - 3] = 0xFF;
    long before = g_allocs;
    RSCACHE_CHECK(
        RSCache_Dat2SpritePackNewDecode(big.bytes, big.size, RSCACHE_SPRITELOAD_FLAG_NONE) == NULL);
    /* Refused before the planes were sized: the pack, its sprite array and
     * palette only. */
    RSCACHE_CHECK(g_allocs - before <= 3);
}

/* ---- textures ---------------------------------------------------------------- */

static void
test_g4_f4_textures(void)
{
    RSCACHE_TEST_GROUP("G4/F4: texture_v1 count 0 allocates nothing; a short record is refused");
    struct RSCache osrs230;
    struct RSCache osrs239;
    RSCACHE_CHECK(RSCache_ProfileByName("osrs230", &osrs230));
    RSCACHE_CHECK(RSCache_ProfileByName("osrs239", &osrs239));

    /* hsl, opaque, count 0, direction, speed. */
    uint8_t empty[] = { 0x12, 0x34, 1, 0, 2, 3 };
    struct RSCache_Dat2Texture* t =
        RSCache_Dat2TextureNewDecodeProfile(&osrs230, (char*)empty, (int)sizeof(empty));
    RSCACHE_CHECK(t != NULL);
    if( t )
    {
        RSCACHE_CHECK_EQ(t->sprite_ids_count, 0);
        RSCACHE_CHECK(t->sprite_ids == NULL);
        RSCACHE_CHECK(t->transforms == NULL);
        RSCACHE_CHECK(t->sprite_types == NULL);
        RSCACHE_CHECK_EQ(t->animation_direction, 2);
        RSCACHE_CHECK_EQ(t->animation_speed, 3);
    }
    RSCache_Dat2TextureFree(t);

    /* One sprite, its transform cut short. */
    uint8_t one[] = { 0x12, 0x34, 1, 1, 0x00, 0x07, 0, 0, 0, 9, 2, 3 };
    for( int len = 0; len < (int)sizeof(one); len++ )
    {
        if( len == 0 )
            continue;
        t = RSCache_Dat2TextureNewDecodeProfile(&osrs230, (char*)one, len);
        RSCACHE_CHECK(t == NULL);
        RSCache_Dat2TextureFree(t);
    }
    t = RSCache_Dat2TextureNewDecodeProfile(&osrs230, (char*)one, (int)sizeof(one));
    RSCACHE_CHECK(t != NULL);
    if( t )
        RSCACHE_CHECK_EQ(t->sprite_ids[0], 7);
    RSCache_Dat2TextureFree(t);

    /* texture_v2 is seven bytes. */
    uint8_t v2[RSCACHE_TEXTURE_V2_LENGTH] = { 0x00, 0x05, 0x12, 0x34, 1, 2, 3 };
    for( int len = 1; len < RSCACHE_TEXTURE_V2_LENGTH; len++ )
    {
        t = RSCache_Dat2TextureNewDecodeProfile(&osrs239, (char*)v2, len);
        RSCACHE_CHECK(t == NULL);
        RSCache_Dat2TextureFree(t);
    }
    t = RSCache_Dat2TextureNewDecodeProfile(&osrs239, (char*)v2, (int)sizeof(v2));
    RSCACHE_CHECK(t != NULL);
    RSCache_Dat2TextureFree(t);
}

/* ---- G3 ------------------------------------------------------------------------ */

static void
test_g3_rasterizer(void)
{
    RSCACHE_TEST_GROUP("G3: a repeated rasterizer field 0 frees the shapes it replaces");
    struct RSCache rs643;
    RSCACHE_CHECK(RSCache_ProfileByName("rs643", &rs643));
    /* One operation: id 0, type 29 (rasterizer), cache 0, two fields, both 0,
     * each one line; then no inputs, and the three output selectors. */
    const uint8_t line[] = { 0, 0, 1, 0, 2, 0, 3, 0, 4, 0xAA, 0xBB, 0xCC, 1 };
    uint8_t rec[64];
    int n = 0;
    rec[n++] = 1;
    rec[n++] = 0;
    rec[n++] = 29;
    rec[n++] = 0;
    rec[n++] = 2;
    for( int f = 0; f < 2; f++ )
    {
        rec[n++] = 0;    /* field 0 */
        rec[n++] = 1;    /* one shape */
        memcpy(rec + n, line, sizeof(line));
        n += (int)sizeof(line);
    }
    rec[n++] = 0;
    rec[n++] = 0;
    rec[n++] = 0;
    long live = g_live;
    struct RSCache_Dat2ProcTexture* t =
        RSCache_Dat2ProcTextureNewDecodeProfile(&rs643, (const char*)rec, n, 1);
    RSCACHE_CHECK(t != NULL);
    if( t )
    {
        RSCACHE_CHECK_EQ(t->operation_count, 1);
        RSCACHE_CHECK_EQ(t->operations[0].u.rasterizer.shape_count, 1);
    }
    RSCache_Dat2ProcTextureFree(t);
    RSCACHE_CHECK_EQ(g_live, live);
}

static void
test_g7_proctex_truncated(void)
{
    RSCACHE_TEST_GROUP("G7: a truncated procedural texture or materials table is refused");
    static const char* const k_profiles[] = { "rs530", "rs643" };
    for( size_t p = 0; p < sizeof(k_profiles) / sizeof(k_profiles[0]); p++ )
    {
        struct RSCache prof;
        RSCACHE_CHECK(RSCache_ProfileByName(k_profiles[p], &prof));
        bool v2 = RSCache_ProfileRev(&prof)->gfx.proctex == &RSCACHE_PROCTEX_V2;
        /* Two operations: a constant (type 0, field 0 = 0x80) and an
         * arithmetic (type 7, field 0 = 1) wired to it twice; the selectors;
         * the ten-byte tail. */
        uint8_t rec[64];
        int n = 0;
        rec[n++] = 2;
        rec[n++] = 0, rec[n++] = 0, rec[n++] = 0, rec[n++] = 1, rec[n++] = 0, rec[n++] = 0x80;
        rec[n++] = 1, rec[n++] = 7, rec[n++] = 0, rec[n++] = 1, rec[n++] = 0, rec[n++] = 1;
        rec[n++] = 0, rec[n++] = 0;
        rec[n++] = 1, rec[n++] = 0;
        if( v2 )
            rec[n++] = 0;
        int selectors_end = n;
        static const uint8_t k_tail[] = { 1, 0, 1, 1, 2, 0xFE, 3, 0x22, 4, 1 };
        memcpy(rec + n, k_tail, sizeof(k_tail));
        n += (int)sizeof(k_tail);

        struct RSCache_Dat2ProcTexture* t =
            RSCache_Dat2ProcTextureNewDecodeProfile(&prof, (const char*)rec, n, 5);
        RSCACHE_CHECK(t != NULL);
        if( t )
        {
            RSCACHE_CHECK_EQ(t->_consumed, n);
            RSCACHE_CHECK_EQ(t->operation_count, 2);
            RSCACHE_CHECK_EQ(t->colour_op, 1);
            RSCACHE_CHECK_EQ(t->anim_u, -2);
            RSCACHE_CHECK(t->has_trailing);
        }
        RSCache_Dat2ProcTextureFree(t);

        /* The program without its (optional) tail is whole. */
        t = RSCache_Dat2ProcTextureNewDecodeProfile(&prof, (const char*)rec, selectors_end, 5);
        RSCACHE_CHECK(t != NULL);
        if( t )
            RSCACHE_CHECK_EQ(t->_consumed, selectors_end);
        RSCache_Dat2ProcTextureFree(t);

        /* Every cut before the last selector is a truncated program. */
        int refused = 0;
        for( int len = 1; len < selectors_end; len++ )
        {
            t = RSCache_Dat2ProcTextureNewDecodeProfile(&prof, (const char*)rec, len, 5);
            if( !t )
                refused++;
            RSCache_Dat2ProcTextureFree(t);
        }
        RSCACHE_CHECK_EQ(refused, selectors_end - 1);

        /* Materials: two present materials, the base columns only. */
        uint8_t mat[64];
        int m = 0;
        mat[m++] = 0, mat[m++] = 2, mat[m++] = 1, mat[m++] = 1;
        int columns = RSCache_ProfileRev(&prof)->gfx.materials == &RSCACHE_MATERIAL_V1 ? 8 : 7;
        for( int c = 0; c < columns * 2; c++ )
            mat[m++] = (uint8_t)(c + 1);
        mat[m++] = 0x12, mat[m++] = 0x34, mat[m++] = 0x56, mat[m++] = 0x78;
        struct RSCache_Dat2MaterialTable* table =
            RSCache_Dat2MaterialTableNewDecodeProfile(&prof, (const char*)mat, m);
        RSCACHE_CHECK(table != NULL);
        if( table )
        {
            RSCACHE_CHECK_EQ(table->_consumed, m);
            RSCACHE_CHECK_EQ(table->materials[1].average_hsl, 0x5678);
        }
        RSCache_Dat2MaterialTableFree(table);
        refused = 0;
        for( int len = 2; len < m; len++ )
        {
            table = RSCache_Dat2MaterialTableNewDecodeProfile(&prof, (const char*)mat, len);
            if( !table )
                refused++;
            RSCache_Dat2MaterialTableFree(table);
        }
        RSCACHE_CHECK_EQ(refused, m - 2);
    }
}

static void
test_g8_font_metrics_encode(void)
{
    RSCACHE_TEST_GROUP("G8: font metrics write back byte for byte; a value past a byte is refused");
    uint8_t blob[RSCACHE_DAT2_FONT_METRICS_V2_SIZE];
    uint8_t out[RSCACHE_DAT2_FONT_METRICS_V2_SIZE];
    for( int i = 0; i < (int)sizeof(blob); i++ )
        blob[i] = (uint8_t)(i * 7 + 3); /* every byte distinct from zero runs */
    static const struct
    {
        const struct RSCache_FontMetricsForm* form;
        uint32_t size;
    } k_forms[] = {
        { &RSCACHE_FONT_METRICS_V1, RSCACHE_DAT2_FONT_METRICS_V1_SIZE },
        { &RSCACHE_FONT_METRICS_V2, RSCACHE_DAT2_FONT_METRICS_V2_SIZE },
    };
    for( int f = 0; f < 2; f++ )
    {
        struct RSCache_Dat2FontMetrics m;
        RSCACHE_CHECK(RSCache_Dat2FontMetricsDecodeForm(k_forms[f].form, blob, (int)k_forms[f].size, &m));
        memset(out, 0, sizeof(out));
        uint32_t n = RSCache_Dat2FontMetricsEncodeForm(k_forms[f].form, &m, out, sizeof(out));
        RSCACHE_CHECK_EQ(n, k_forms[f].size);
        RSCACHE_CHECK(n == k_forms[f].size && memcmp(out, blob, n) == 0);
        m.advance[65] = 256;
        RSCACHE_CHECK_EQ(RSCache_Dat2FontMetricsEncodeForm(k_forms[f].form, &m, out, sizeof(out)), 0u);
        m.advance[65] = 0;
        m.ascent = -1;
        RSCACHE_CHECK_EQ(RSCache_Dat2FontMetricsEncodeForm(k_forms[f].form, &m, out, sizeof(out)), 0u);
    }
    /* Through the profile: RS2 643 names v2. */
    struct RSCache rs643;
    RSCACHE_CHECK(RSCache_ProfileByName("rs643", &rs643));
    struct RSCache_Dat2FontMetrics m;
    RSCACHE_CHECK(RSCache_Dat2FontMetricsDecodeProfile(&rs643, blob, (int)sizeof(blob), &m));
    RSCACHE_CHECK_EQ(m.rs2_vertical[3], blob[262]);
    RSCACHE_CHECK_EQ(RSCache_Dat2FontMetricsEncodeProfile(&rs643, &m, out, sizeof(out)), (uint32_t)sizeof(blob));
    RSCACHE_CHECK(memcmp(out, blob, sizeof(blob)) == 0);
}

static void
test_g9_texture_unread_run(void)
{
    RSCACHE_TEST_GROUP("G9: a multi-sprite texture keeps its unread run and writes back byte for byte");
    static const uint8_t k_rec[] = {
        0x12, 0x34,             /* average hsl */
        1,                      /* opaque */
        3,                      /* three sprites */
        0x00, 0x0A, 0x00, 0x0B, 0x00, 0x0C,
        1, 2,                   /* types */
        0x77, 0x88,             /* the run the client ignores */
        0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3,
        4, 5,                   /* animation direction, speed */
    };
    struct RSCache rs643;
    RSCACHE_CHECK(RSCache_ProfileByName("rs643", &rs643));
    RSCACHE_CHECK(RSCache_ProfileRev(&rs643)->gfx.texture == &RSCACHE_TEXTURE_V1);
    struct RSCache_Dat2Texture* t =
        RSCache_Dat2TextureNewDecodeProfile(&rs643, (char*)k_rec, (int)sizeof(k_rec));
    RSCACHE_CHECK(t != NULL);
    if( !t )
        return;
    RSCACHE_CHECK(t->sprite_unread != NULL);
    uint8_t out[256];
    uint32_t n = RSCache_Dat2TextureEncodeProfile(&rs643, t, out, sizeof(out));
    RSCACHE_CHECK_EQ(n, (uint32_t)sizeof(k_rec));
    RSCACHE_CHECK(n == sizeof(k_rec) && memcmp(out, k_rec, sizeof(k_rec)) == 0);
    RSCache_Dat2TextureFree(t);
}

int
main(void)
{
    struct RSCache_Allocator counting = {
        count_malloc, count_calloc, count_realloc, count_free, NULL,
    };
    RSCache_SetAllocator(&counting);

    test_g1_palette_bound();
    test_g2_profile_alpha();
    test_g5_exact();
    test_g6_truncated();
    test_g4_f4_textures();
    test_g3_rasterizer();
    test_g7_proctex_truncated();
    test_g8_font_metrics_encode();
    test_g9_texture_unread_run();

    RSCACHE_TEST_GROUP("nothing the tests decoded is still allocated");
    RSCACHE_CHECK_EQ(g_live, 0);

    if( rscache_test_failures )
    {
        printf("gfx-fixes: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("gfx-fixes: %d checks passed\n", rscache_test_checks);
    return 0;
}

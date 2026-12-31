/*
 * Direct tests for contract faults found across the library and its tools,
 * one group per fix.
 *
 *   D1  Deallocators asserted on NULL: Dat2ConfigParamFree / FreeInplace,
 *       EntityOpsFreeInplace, OpcodeCodecRecordFree (on a NULL record) and
 *       CS2_TypingsFree (dereferenced it). `free(NULL)` is the idiom; every
 *       *Free / *FreeInplace accepts NULL.
 *   P1  A dat1 font glyph of width 0 summed its right-hand column at
 *       `mask[w + y * w - 1]`, which is mask[-1] at y = 0 (both layouts), and
 *       the 94-record layout read its left-hand column out of a zero-length
 *       mask. A zero-width glyph now reads nothing: both columns count as
 *       blank, so its advance is 0.
 *   A1  RSCache_Dat2SpriteGetPixels returns a buffer from the RSCache
 *       allocator, and callers released it with libc free(): there is now a
 *       matching RSCache_Dat2SpritePixelsFree.
 *   S1  cachepack wrote a sprite pack's BMPs with its own alpha rule (a
 *       sprite_pack_v1 decode, whatever the revision): it now decodes through
 *       the profile's form (cp_sprite.c), so a 232+ OldSchool pack shows a
 *       non-zero index opaque, as the client draws it.
 *
 * Nothing here needs a cache: the fonts and packs are built in memory.
 */
#include "rscache_test.h"

#include "cp_sprite.h"
#include "cs2/cs2_ir.h"
#include "datatypes/dat1_pix_font.h"
#include "datatypes/dat2_config_param.h"
#include "datatypes/dat2_entity_ops.h"
#include "datatypes/dat2_sprites.h"
#include "opcode_codec.h"
#include "rscache.h"
#include "rscache_alloc.h"
#include "rscache_profile.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- an allocator that fences every block ------------------------------------
 *
 * Each block sits between two fences of 0x11 bytes, so an int read just
 * outside it is 0x11111111 rather than whatever the heap had there -- a read
 * past either end shows up as a large value in the sum it lands in. It also
 * counts live blocks, and tags them, so a block it did not hand out (or a
 * block of its handed to libc free) is caught by the count. */

#define FENCE 32 /* bytes each side; the first 16 of the front fence hold the header */
#define TAG 0x5eedf00du

struct FenceHeader
{
    size_t size;
    uint32_t tag;
};

static long g_fence_live = 0;
static long g_fence_foreign = 0;

static void*
fence_malloc(
    size_t size,
    void* user)
{
    (void)user;
    unsigned char* raw = malloc(size + 2 * FENCE);
    assert(raw);
    memset(raw, 0x11, size + 2 * FENCE);
    struct FenceHeader* h = (struct FenceHeader*)raw;
    h->size = size;
    h->tag = TAG;
    g_fence_live++;
    return raw + FENCE;
}

static void*
fence_calloc(
    size_t count,
    size_t size,
    void* user)
{
    unsigned char* p = fence_malloc(count * size, user);
    memset(p, 0, count * size);
    return p;
}

static void
fence_free(
    void* ptr,
    void* user)
{
    (void)user;
    if( !ptr )
        return;
    unsigned char* raw = (unsigned char*)ptr - FENCE;
    struct FenceHeader* h = (struct FenceHeader*)raw;
    if( h->tag != TAG )
    {
        g_fence_foreign++;
        return;
    }
    h->tag = 0;
    g_fence_live--;
    free(raw);
}

static void*
fence_realloc(
    void* ptr,
    size_t size,
    void* user)
{
    if( !ptr )
        return fence_malloc(size, user);
    struct FenceHeader* h = (struct FenceHeader*)((unsigned char*)ptr - FENCE);
    unsigned char* p = fence_malloc(size, user);
    memcpy(p, ptr, h->size < size ? h->size : size);
    fence_free(ptr, user);
    return p;
}

static struct RSCache_Allocator g_saved_allocator;

static void
fence_install(void)
{
    static const struct RSCache_Allocator fence = {
        fence_malloc, fence_calloc, fence_realloc, fence_free, NULL,
    };
    g_saved_allocator = g_rscache_allocator;
    g_fence_live = 0;
    g_fence_foreign = 0;
    RSCache_SetAllocator(&fence);
}

static void
fence_remove(void)
{
    RSCache_SetAllocator(&g_saved_allocator);
}

/* ---- D1 -------------------------------------------------------------------- */

static void
test_d1_deallocators_accept_null(void)
{
    RSCACHE_TEST_GROUP("D1: deallocators accept NULL");
    RSCache_Dat2ConfigParamFreeInplace(NULL);
    RSCache_Dat2ConfigParamFree(NULL);
    RSCache_EntityOpsFreeInplace(NULL);
    RSCache_OpcodeCodecRecordFree(NULL, NULL);
    RSCache_CS2_TypingsFree(NULL);
    RSCache_Dat2SpritePixelsFree(NULL);
    RSCACHE_CHECK(true);
}

/* ---- P1 -------------------------------------------------------------------- */

#define GLYPH_H 8
#define INDEX_LEAD 6 /* the .dat's stated offset, plus the 4 the reader skips */

/* A font of `count` records, every glyph 3 x GLYPH_H and solid, but record
 * `narrow` 0 x GLYPH_H. */
static void
font_build(
    int count,
    int narrow,
    unsigned char** index_out,
    int* index_size_out,
    unsigned char** data_out,
    int* data_size_out)
{
    int index_size = INDEX_LEAD + 1 + count * 7;
    unsigned char* index = calloc(1, (size_t)index_size);
    int data_size = 2 + (count - 1) * 3 * GLYPH_H;
    unsigned char* data = calloc(1, (size_t)data_size);
    assert(index);
    assert(data);

    data[0] = (unsigned char)((INDEX_LEAD - 4) >> 8);
    data[1] = (unsigned char)((INDEX_LEAD - 4) & 0xFF);
    int ip = INDEX_LEAD;
    index[ip++] = 1; /* palette count: nothing to skip */
    int dp = 2;
    for( int i = 0; i < count; i++ )
    {
        int w = i == narrow ? 0 : 3;
        index[ip++] = 0;
        index[ip++] = 2;
        index[ip++] = (unsigned char)(w >> 8);
        index[ip++] = (unsigned char)(w & 0xFF);
        index[ip++] = (unsigned char)(GLYPH_H >> 8);
        index[ip++] = (unsigned char)(GLYPH_H & 0xFF);
        index[ip++] = 0; /* row major */
        for( int j = 0; j < w * GLYPH_H; j++ )
            data[dp++] = 1;
    }
    assert(dp == data_size);
    *index_out = index;
    *index_size_out = index_size;
    *data_out = data;
    *data_size_out = data_size;
}

static void
test_p1_zero_width_glyph(void)
{
    RSCACHE_TEST_GROUP("P1: a zero-width dat1 glyph reads nothing outside its mask");
    unsigned char* index;
    unsigned char* data;
    int index_size;
    int data_size;

    /* 94-record layout: record 0 is 'A'. */
    font_build(94, 0, &index, &index_size, &data, &data_size);
    fence_install();
    struct RSCache_Dat1PixFont* font =
        RSCache_Dat1PixFontNewDecode(data, data_size, index, index_size);
    RSCACHE_CHECK(font != NULL);
    if( font )
    {
        /* Both columns blank: w + 2 - 1 - 1. A read past the mask lands on a
         * fence and keeps one or both pixels of padding. */
        RSCACHE_CHECK_EQ(font->char_advance[0], 0);
        RSCACHE_CHECK_EQ(font->char_offset_x[0], 0);
        RSCACHE_CHECK_EQ(font->draw_width['A'], 0);
        /* w > 0 unchanged: a solid 3-wide glyph keeps both pixels. */
        RSCACHE_CHECK_EQ(font->char_advance[1], 5);
        RSCACHE_CHECK_EQ(font->draw_width['B'], 5);
        RSCache_Dat1PixFontFree(font);
    }
    RSCACHE_CHECK_EQ(g_fence_live, 0);
    fence_remove();
    free(index);
    free(data);

    /* 256-record layout: record 65 is 'A'. */
    font_build(256, 'A', &index, &index_size, &data, &data_size);
    fence_install();
    font = RSCache_Dat1PixFontFullNewDecode(data, data_size, index, index_size, 0);
    RSCACHE_CHECK(font != NULL);
    if( font )
    {
        RSCACHE_CHECK_EQ(font->char_advance[0], 0);
        RSCACHE_CHECK_EQ(font->char_offset_x[0], 0);
        RSCACHE_CHECK_EQ(font->draw_width['A'], 0);
        RSCACHE_CHECK_EQ(font->draw_width['B'], 5);
        RSCache_Dat1PixFontFree(font);
    }
    RSCACHE_CHECK_EQ(g_fence_live, 0);
    fence_remove();
    free(index);
    free(data);
}

/* ---- a one-sprite pack (A1, S1) --------------------------------------------- */

struct Pack
{
    uint8_t bytes[256];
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

/* One w x 1 sprite, row-major, with an alpha plane; `colours` are palette
 * entries 1.. (entry 0 is transparent and not stored). */
static void
pack_build(
    struct Pack* p,
    int w,
    const uint8_t* idx,
    const uint8_t* alpha,
    const int* colours,
    int colour_count)
{
    p->size = 0;
    p->bytes[p->size++] = (uint8_t)FLAG_ALPHA;
    for( int i = 0; i < w; i++ )
        p->bytes[p->size++] = idx[i];
    for( int i = 0; i < w; i++ )
        p->bytes[p->size++] = alpha[i];
    for( int i = 0; i < colour_count; i++ )
    {
        p->bytes[p->size++] = (uint8_t)(colours[i] >> 16);
        p->bytes[p->size++] = (uint8_t)(colours[i] >> 8);
        p->bytes[p->size++] = (uint8_t)colours[i];
    }
    put2(p, w);
    put2(p, 1);
    p->bytes[p->size++] = (uint8_t)colour_count;
    put2(p, 0); /* offset x */
    put2(p, 0); /* offset y */
    put2(p, w); /* crop width */
    put2(p, 1); /* crop height */
    put2(p, 1); /* count */
}

/* ---- A1 -------------------------------------------------------------------- */

static void
test_a1_pixels_free_matches_allocator(void)
{
    RSCACHE_TEST_GROUP("A1: GetPixels' buffer goes back through the RSCache allocator");
    struct Pack p;
    const uint8_t idx[2] = { 1, 0 };
    const uint8_t alpha[2] = { 0xFF, 0x00 };
    const int colours[1] = { 0x112233 };
    pack_build(&p, 2, idx, alpha, colours, 1);

    fence_install();
    struct RSCache_Dat2SpritePack* pack =
        RSCache_Dat2SpritePackNewDecode(p.bytes, p.size, RSCACHE_SPRITELOAD_FLAG_NONE);
    RSCACHE_CHECK(pack != NULL);
    if( pack )
    {
        long before = g_fence_live;
        int* px =
            RSCache_Dat2SpriteGetPixels(&pack->sprites[0], pack->palette, pack->palette_length, 0);
        RSCACHE_CHECK(px != NULL);
        RSCACHE_CHECK_EQ(g_fence_live, before + 1);
        if( px )
            RSCACHE_CHECK_EQ(px[0] & 0xFFFFFF, 0x112233);
        RSCache_Dat2SpritePixelsFree(px);
        RSCACHE_CHECK_EQ(g_fence_live, before);
        RSCache_Dat2SpritePackFree(pack);
    }
    RSCACHE_CHECK_EQ(g_fence_live, 0);
    RSCACHE_CHECK_EQ(g_fence_foreign, 0);
    fence_remove();
}

/* ---- S1 -------------------------------------------------------------------- */

static void
test_s1_cachepack_sprite_form(void)
{
    RSCACHE_TEST_GROUP("S1: cachepack's BMP pixels follow the profile's sprite form");
    struct Pack p;
    /* index 1 with a soft stored alpha, index 0 with a stored alpha too. */
    const uint8_t idx[3] = { 1, 0, 2 };
    const uint8_t alpha[3] = { 0x40, 0x20, 0xFF };
    const int colours[2] = { 0x445566, 0x0A0B0C };
    pack_build(&p, 3, idx, alpha, colours, 2);

    struct RSCache osrs230;
    struct RSCache osrs239;
    RSCACHE_CHECK(RSCache_ProfileByName("osrs230", &osrs230));
    RSCACHE_CHECK(RSCache_ProfileByName("osrs239", &osrs239));

    struct RSCache_Dat2SpritePack* a = cp_sprite_pack_decode(&osrs230, p.bytes, p.size);
    struct RSCache_Dat2SpritePack* b = cp_sprite_pack_decode(&osrs239, p.bytes, p.size);
    RSCACHE_CHECK(a != NULL);
    RSCACHE_CHECK(b != NULL);
    if( a && b )
    {
        int pa[3];
        int pb[3];
        cp_sprite_bmp_pixels(a, 0, pa);
        cp_sprite_bmp_pixels(b, 0, pb);
        /* sprite_pack_v1 (230): the stored plane as stored. */
        RSCACHE_CHECK_EQ((uint32_t)pa[0], 0x40445566u);
        RSCACHE_CHECK_EQ((uint32_t)pa[1], 0x20000000u);
        RSCACHE_CHECK_EQ((uint32_t)pa[2], 0xFF0A0B0Cu);
        /* sprite_pack_v2 (239): a non-zero index is opaque, as the client
         * draws it; index 0 keeps its stored alpha. */
        RSCACHE_CHECK_EQ((uint32_t)pb[0], 0xFF445566u);
        RSCACHE_CHECK_EQ((uint32_t)pb[1], 0x20000000u);
        RSCACHE_CHECK_EQ((uint32_t)pb[2], 0xFF0A0B0Cu);
        /* The same reading the library gives a caller holding the profile. */
        struct RSCache_Dat2SpritePack* lib = RSCache_Dat2SpritePackNewDecodeProfile(
            &osrs239, p.bytes, p.size, RSCACHE_SPRITELOAD_FLAG_NONE);
        RSCACHE_CHECK(lib != NULL);
        if( lib )
        {
            for( int i = 0; i < 3; i++ )
                RSCACHE_CHECK_EQ(((uint32_t)pb[i] >> 24), lib->sprites[0].pixel_alphas[i]);
        }
        RSCache_Dat2SpritePackFree(lib);
    }
    RSCache_Dat2SpritePackFree(a);
    RSCache_Dat2SpritePackFree(b);
}

int
main(void)
{
    test_d1_deallocators_accept_null();
    test_p1_zero_width_glyph();
    test_a1_pixels_free_matches_allocator();
    test_s1_cachepack_sprite_form();

    if( rscache_test_failures )
    {
        printf("contract-fixes: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("contract-fixes: %d checks passed\n", rscache_test_checks);
    return 0;
}

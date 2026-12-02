/*
 * PngDecode in steps (engine/png_decode.h) gives the same pixels as the
 * one-call decode, whatever the budget, for every row filter, both colour
 * types and all three alpha forms; a stream cut short, or one with bytes past
 * the image, fails; steps ended part way hold nothing.
 *
 * The world map's overview PNGs are decoded this way on the deferred queue
 * (task_dat2_worldmap_load.c), a 256 KB piece a step, so no step of the
 * decode is longer than a slice can absorb.
 *
 *   make -C src test-png-decode-steps
 */

#include "engine/png_decode.h"
#include "mem/torirs_mem.h"

#include "miniz.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static int
paeth(int a, int b, int c)
{
    int p = a + b - c;
    int pa = abs(p - a);
    int pb = abs(p - b);
    int pc = abs(p - c);
    if( pa <= pb && pa <= pc )
        return a;
    if( pb <= pc )
        return b;
    return c;
}

static void
put_u32(uint8_t* out, uint32_t v)
{
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
}

/* A PNG of `w` x `h` pixels of `bpp` bytes (3: colour type 2, 4: type 6),
 * row r filtered with filter r % 5, its IDAT split in two chunks.
 * `extra` bytes of junk rows are compressed past the image. The decoder
 * does not check CRCs, so they are left 0. */
static uint8_t*
make_png(
    int w,
    int h,
    int bpp,
    uint8_t const* image,
    int extra,
    int cut,
    int* out_size)
{
    int stride = w * bpp;
    size_t raw_size = (size_t)h * (stride + 1) + (size_t)extra;
    uint8_t* raw = calloc(1, raw_size);
    mz_ulong z_size = mz_compressBound((mz_ulong)raw_size);
    uint8_t* z = malloc(z_size);
    uint8_t* png;
    size_t at = 0;
    size_t half;

    assert(raw);
    assert(z);
    for( int r = 0; r < h; r++ )
    {
        int filter = r % 5;
        uint8_t* line = raw + (size_t)r * (stride + 1);
        uint8_t const* cur = image + (size_t)r * stride;
        uint8_t const* up = r > 0 ? image + (size_t)(r - 1) * stride : NULL;

        line[0] = (uint8_t)filter;
        for( int i = 0; i < stride; i++ )
        {
            int a = i >= bpp ? cur[i - bpp] : 0;
            int b = up ? up[i] : 0;
            int c = (up && i >= bpp) ? up[i - bpp] : 0;
            int pred = filter == 1 ? a : filter == 2 ? b : filter == 3 ? ((a + b) >> 1) : filter == 4 ? paeth(a, b, c) : 0;
            line[1 + i] = (uint8_t)(cur[i] - pred);
        }
    }
    for( int i = 0; i < extra; i++ )
        raw[(size_t)h * (stride + 1) + i] = (uint8_t)i;
    if( mz_compress(z, &z_size, raw, (mz_ulong)raw_size) != MZ_OK )
        abort();
    if( cut > 0 && (mz_ulong)cut < z_size )
        z_size -= (mz_ulong)cut;
    png = calloc(1, 8 + 25 + 2 * 12 + z_size + 12);
    assert(png);
    memcpy(png, "\x89PNG\r\n\x1a\n", 8);
    at = 8;
    put_u32(png + at, 13);
    memcpy(png + at + 4, "IHDR", 4);
    put_u32(png + at + 8, (uint32_t)w);
    put_u32(png + at + 12, (uint32_t)h);
    png[at + 16] = 8;
    png[at + 17] = bpp == 4 ? 6 : 2;
    at += 25;
    half = z_size / 2;
    put_u32(png + at, (uint32_t)half);
    memcpy(png + at + 4, "IDAT", 4);
    memcpy(png + at + 8, z, half);
    at += 12 + half;
    put_u32(png + at, (uint32_t)(z_size - half));
    memcpy(png + at + 4, "IDAT", 4);
    memcpy(png + at + 8, z + half, z_size - half);
    at += 12 + (z_size - half);
    put_u32(png + at, 0);
    memcpy(png + at + 4, "IEND", 4);
    at += 12;
    free(raw);
    free(z);
    *out_size = (int)at;
    return png;
}

static uint32_t
expect_pixel(
    uint8_t const* image,
    int bpp,
    int i,
    enum PngDecodeAlpha alpha)
{
    uint8_t const* p = image + (size_t)i * bpp;
    uint32_t a = 0;
    if( alpha == PNG_DECODE_ALPHA_KEEP )
        a = bpp == 4 ? p[3] : 0xFFu;
    else if( alpha == PNG_DECODE_ALPHA_OPAQUE )
        a = 0xFFu;
    return (a << 24) | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

/* Decode in steps of `budget` bytes; true when every pixel is the image's. */
static bool
steps_match(
    uint8_t const* png,
    int png_size,
    uint8_t const* image,
    int w,
    int h,
    int bpp,
    size_t budget,
    enum PngDecodeAlpha alpha,
    int* out_steps)
{
    struct PngDecodeSteps steps;
    enum PngDecodeStep step;
    uint32_t* pixels = NULL;
    int pw = 0;
    int ph = 0;
    bool same = true;

    *out_steps = 0;
    if( !PngDecode_StepsBegin(&steps, ToriMem_Assets(), png, png_size, alpha) )
        return false;
    do
    {
        step = PngDecode_StepsRun(&steps, budget);
        (*out_steps)++;
    } while( step == PNG_DECODE_STEP_MORE );
    if( step != PNG_DECODE_STEP_DONE )
    {
        PngDecode_StepsEnd(&steps);
        return false;
    }
    PngDecode_StepsTake(&steps, &pw, &ph, &pixels);
    PngDecode_StepsEnd(&steps);
    same = pw == w && ph == h;
    for( int i = 0; same && i < w * h; i++ )
        same = pixels[i] == expect_pixel(image, bpp, i, alpha);
    ToriMem_Free(ToriMem_Assets(), pixels);
    return same;
}

static void
test_every_budget_same_pixels(int bpp)
{
    int const w = 37;
    int const h = 23;
    uint8_t* image = malloc((size_t)w * h * bpp);
    uint8_t* png;
    int png_size;
    uint32_t* one = NULL;
    int ow = 0;
    int oh = 0;
    size_t const budgets[] = { 1, 7, (size_t)w * bpp + 1, 1000, 1 << 20 };

    printf("TEST: colour type %d: steps of any budget give the one-call decode's pixels\n", bpp == 4 ? 6 : 2);
    assert(image);
    srand(bpp);
    for( int i = 0; i < w * h * bpp; i++ )
        image[i] = (uint8_t)(rand() & 0xFF);
    png = make_png(w, h, bpp, image, 0, 0, &png_size);

    CHECK(PngDecode_Rgb(ToriMem_Assets(), png, png_size, &ow, &oh, &one) && ow == w && oh == h,
        "the one-call decode failed");
    for( int i = 0; one && i < w * h; i++ )
        if( one[i] != expect_pixel(image, bpp, i, PNG_DECODE_ALPHA_ZERO) )
        {
            CHECK(0, "the one-call decode differs at pixel %d", i);
            break;
        }
    ToriMem_Free(ToriMem_Assets(), one);
    for( size_t b = 0; b < sizeof(budgets) / sizeof(budgets[0]); b++ )
        for( int alpha = PNG_DECODE_ALPHA_ZERO; alpha <= PNG_DECODE_ALPHA_OPAQUE; alpha++ )
        {
            int n = 0;
            CHECK(steps_match(png, png_size, image, w, h, bpp, budgets[b], (enum PngDecodeAlpha)alpha, &n),
                "steps of %zu bytes (alpha form %d) differ from the image", budgets[b], alpha);
            if( budgets[b] == 1 )
                CHECK(n > h, "a 1-byte budget took only %d steps", n);
        }
    free(png);
    free(image);
}

static void
test_bad_streams_fail(void)
{
    int const w = 16;
    int const h = 16;
    uint8_t image[16 * 16 * 3];
    uint8_t* png;
    int png_size;
    int n;
    struct PngDecodeSteps steps;

    printf("TEST: a stream cut short, or one past the image, fails; steps ended part way hold nothing\n");
    for( size_t i = 0; i < sizeof(image); i++ )
        image[i] = (uint8_t)(i * 7);
    png = make_png(w, h, 3, image, 0, 9, &png_size);
    CHECK(!steps_match(png, png_size, image, w, h, 3, 64, PNG_DECODE_ALPHA_OPAQUE, &n), "a cut stream decoded");
    free(png);
    png = make_png(w, h, 3, image, 100, 0, &png_size);
    CHECK(!steps_match(png, png_size, image, w, h, 3, 64, PNG_DECODE_ALPHA_OPAQUE, &n),
        "a stream with rows past the image decoded");
    free(png);
    /* Ended after one step: everything released (ToriMem checks at exit). */
    png = make_png(w, h, 3, image, 0, 0, &png_size);
    CHECK(PngDecode_StepsBegin(&steps, ToriMem_Assets(), png, png_size, PNG_DECODE_ALPHA_OPAQUE), "begin failed");
    CHECK(PngDecode_StepsRun(&steps, 8) == PNG_DECODE_STEP_MORE, "an 8-byte step finished a 16x16 image");
    PngDecode_StepsEnd(&steps);
    PngDecode_StepsEnd(&steps);
    free(png);
}

int
main(void)
{
    test_every_budget_same_pixels(3);
    test_every_budget_same_pixels(4);
    test_bad_streams_fail();
    if( g_failures )
    {
        printf("png_decode_steps_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("png_decode_steps_test: OK\n");
    return 0;
}

/*
 * The software renderers' speed check (platform_renderer_soft3d_check.h).
 *
 * Its village must be a picture: most of the screen covered, and much the same one in
 * every mode, or the modes would be timed on different work. And the choice: the
 * painter, unless another is clearly faster.
 *
 * TORIRS_SOFT3D_CHECK_BMP=<prefix> writes <prefix><kind>.bmp to look at, and
 * TORIRS_SOFT3D_CHECK_TIMES=1 prints what this machine takes.
 */
#include "platform/platform_renderer_soft3d_check.h"

#include "platform/platform_renderer_soft3d.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define W 765
#define H 503

static int failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                   \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fputc('\n', stderr);                                                                   \
            failures++;                                                                            \
        }                                                                                          \
    } while( 0 )

static uint64_t
clock_us(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000u + (uint64_t)now.tv_nsec / 1000u;
}

static void
write_bmp(
    char const* prefix,
    int kind,
    int const* pixels)
{
    unsigned char head[54] = { 'B', 'M' };
    char path[512];
    FILE* file;
    int const fields[][2] = { { 2, 54 + W * H * 4 }, { 10, 54 }, { 14, 40 }, { 18, W }, { 22, -H } };

    for( size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++ )
        for( int b = 0; b < 4; b++ )
            head[fields[i][0] + b] = (unsigned char)((unsigned)fields[i][1] >> (8 * b));
    head[26] = 1;
    head[28] = 32;
    snprintf(path, sizeof(path), "%s%d.bmp", prefix, kind);
    file = fopen(path, "wb");
    assert(file);
    fwrite(head, 1, sizeof(head), file);
    fwrite(pixels, sizeof(*pixels), W * H, file);
    fclose(file);
}

static enum ToriRS_RendererKind
best(
    int painter,
    int depth,
    int rs)
{
    struct ToriPlatform_Soft3D_CheckTime const times[] = {
        { TORIRS_RENDERER_KIND_SOFTWARE, painter },
        { TORIRS_RENDERER_KIND_SOFTWARE_DEPTH, depth },
        { TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF, rs },
    };

    return ToriPlatform_Soft3D_CheckBest(times, 3);
}

/** How far apart two pixels are in the channel they differ in most. */
static int
apart(
    int a,
    int b)
{
    int most = 0;

    for( int shift = 0; shift < 24; shift += 8 )
    {
        int const d = abs((a >> shift & 255) - (b >> shift & 255));

        most = d > most ? d : most;
    }
    return most;
}

int
main(void)
{
    static enum ToriRS_RendererKind const kinds[] = { TORIRS_RENDERER_KIND_SOFTWARE,
                                                      TORIRS_RENDERER_KIND_SOFTWARE_DEPTH,
                                                      TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF };
    char const* const bmp = getenv("TORIRS_SOFT3D_CHECK_BMP");
    char const* const print = getenv("TORIRS_SOFT3D_CHECK_TIMES");
    struct ToriPlatform_Soft3D_CheckResult result;
    int* picture[3];

    for( int k = 0; k < 3; k++ )
    {
        int covered = 0, different = 0;

        picture[k] = malloc(W * H * sizeof(int));
        assert(picture[k]);
        ToriPlatform_Soft3D_CheckDraw(kinds[k], picture[k], W, H);
        for( int i = 0; i < W * H; i++ )
        {
            covered += (picture[k][i] & 0xFFFFFF) != (int)(TORIRS_SOFT3D_BG & 0xFFFFFF);
            different += apart(picture[k][i], picture[0][i]) > 24;
        }
        if( bmp )
            write_bmp(bmp, (int)kinds[k], picture[k]);
        CHECK(covered > W * H * 7 / 10, "kind %d covers %d of %d pixels", kinds[k], covered, W * H);
        CHECK(
            different < W * H / 10, "kind %d: %d of %d pixels are not the painter's", kinds[k],
            different, W * H);
    }

    CHECK(best(100, 120, 180) == TORIRS_RENDERER_KIND_SOFTWARE, "the painter is fastest");
    CHECK(best(100, 95, 180) == TORIRS_RENDERER_KIND_SOFTWARE, "a small lead is no lead");
    CHECK(best(100, 80, 180) == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH, "the z-buffer by a fifth");
    CHECK(best(100, 80, 70) == TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF, "the RS z-buffer by more");

    ToriPlatform_Soft3D_Check(W, H, print ? 2000 : 1, clock_us, &result);
    for( int k = 0; k < result.count; k++ )
    {
        CHECK(result.times[k].frame_us > 0, "kind %d took no time", result.times[k].kind);
        if( print )
            printf("  kind %2d %6d us\n", result.times[k].kind, result.times[k].frame_us);
    }
    CHECK(
        result.best == ToriPlatform_Soft3D_CheckBest(result.times, result.count), "best is %d",
        result.best);
    for( int k = 0; k < 3; k++ )
        free(picture[k]);
    printf(failures ? "soft3d_check_test: %d FAILED\n" : "soft3d_check_test: ok\n", failures);
    return failures != 0;
}

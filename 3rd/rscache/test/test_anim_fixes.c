/*
 * Direct tests for the frame / framemap fixes. test_anim_forms.c holds the
 * forms to the pre-forms code with one EXEMPTION per fix; this file tests
 * each fix against what the code must do.
 *
 *   F1  A frame of another framemap, or with more flag bytes than its
 *       framemap has transforms, asserted (data): now a decode failure (NULL).
 *   F2  A frame_v2 value whose shifted wire value leaves the smart range
 *       asserted in the writer: the encoder refuses it (0).
 *   F3  RSCache_Dat2FramemapIdFromFrameArchive read two bytes of any file:
 *       -1 for a file shorter than that.
 *   F4  A framemap or frame that runs short decoded as zeros: now NULL.
 *   F5  Bytes after a frame's value stream (OldSchool archive 12286: 64 frames
 *       of framemap 1941) are kept, and the frame re-encodes byte-exact.
 */
#include "rscache_test.h"

#include "datatypes/dat2_frame.h"
#include "datatypes/dat2_framemap.h"
#include "forms/anim/anim_forms.h"
#include "rscache.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* count 2: types {0, 1}, group lengths {1, 1}, bones {0} {1}. */
static const uint8_t k_framemap[] = { 2, 0, 1, 1, 1, 0, 1 };

static struct RSCache_Dat2Framemap*
framemap(int id)
{
    struct RSCache_Dat2Framemap* fm =
        RSCache_Dat2FramemapNewDecodeForm(&RSCACHE_FRAMEMAP_V1, id, (char*)k_framemap, sizeof(k_framemap));
    assert(fm);
    return fm;
}

static void
test_f4_framemap_short(void)
{
    RSCACHE_TEST_GROUP("F4: a framemap that runs short is refused");
    struct RSCache_Dat2Framemap* fm = framemap(7);
    RSCACHE_CHECK_EQ(fm->length, 2);
    RSCACHE_CHECK_EQ(fm->types[1], 1);
    RSCACHE_CHECK_EQ(fm->bone_groups[1][0], 1);
    RSCache_Dat2FramemapFree(fm);
    for( int len = 1; len < (int)sizeof(k_framemap); len++ )
    {
        fm = RSCache_Dat2FramemapNewDecodeForm(&RSCACHE_FRAMEMAP_V1, 7, (char*)k_framemap, len);
        if( fm )
            printf("   a %d-byte prefix decoded\n", len);
        RSCACHE_CHECK(fm == NULL);
        RSCache_Dat2FramemapFree(fm);
    }
}

static void
test_f1_foreign_frame(void)
{
    RSCACHE_TEST_GROUP("F1: a frame of another framemap, or with too many flags, is a decode failure");
    struct RSCache_Dat2Framemap* fm = framemap(7);
    /* framemap 7, two flags: bone 0 x, bone 1 y; values 8 and -3. */
    uint8_t ok[] = { 0, 7, 2, 1, 2, 64 + 8, 64 - 3 };
    struct RSCache_Dat2Frame* f =
        RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V1, 1, fm, (char*)ok, sizeof(ok));
    RSCACHE_CHECK(f != NULL);
    if( f )
    {
        RSCACHE_CHECK_EQ(f->translator_count, 2);
        RSCACHE_CHECK_EQ(f->translator_arg_x[0], 8);
        RSCACHE_CHECK_EQ(f->translator_arg_y[1], -3);
    }
    RSCache_Dat2FrameFree(f);

    uint8_t other[] = { 0, 9, 2, 1, 2, 64 + 8, 64 - 3 };
    f = RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V1, 1, fm, (char*)other, sizeof(other));
    RSCACHE_CHECK(f == NULL);
    RSCache_Dat2FrameFree(f);

    uint8_t too_many[] = { 0, 7, 3, 1, 2, 1, 64 + 8, 64 - 3, 64 };
    f = RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V1, 1, fm, (char*)too_many, sizeof(too_many));
    RSCACHE_CHECK(f == NULL);
    RSCache_Dat2FrameFree(f);
    RSCache_Dat2FramemapFree(fm);
}

static void
test_f4_frame_short(void)
{
    RSCACHE_TEST_GROUP("F4: a frame that runs short is refused");
    struct RSCache_Dat2Framemap* fm = framemap(7);
    /* A two-byte smart for bone 0 x (0x80 | ...), one byte for bone 1 y. */
    uint8_t ok[] = { 0, 7, 2, 1, 2, 0x81, 0x00, 64 - 3 };
    struct RSCache_Dat2Frame* f =
        RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V1, 1, fm, (char*)ok, sizeof(ok));
    RSCACHE_CHECK(f != NULL);
    RSCache_Dat2FrameFree(f);
    for( int len = 1; len < (int)sizeof(ok); len++ )
    {
        f = RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V1, 1, fm, (char*)ok, len);
        if( f )
            printf("   a %d-byte prefix decoded\n", len);
        RSCACHE_CHECK(f == NULL);
        RSCache_Dat2FrameFree(f);
    }
    RSCache_Dat2FramemapFree(fm);
}

static void
test_f5_trailing(void)
{
    RSCACHE_TEST_GROUP("F5: bytes after the value stream are kept and re-encoded");
    struct RSCache_Dat2Framemap* fm = framemap(7);
    /* As archive 12286: no flags, then bytes the reference never reads. */
    uint8_t frame[] = { 0, 7, 0, 0xDE, 0xAD, 0xBE, 0xEF, 0x01 };
    struct RSCache_Dat2Frame* f =
        RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V1, 1, fm, (char*)frame, sizeof(frame));
    RSCACHE_CHECK(f != NULL);
    if( f )
    {
        RSCACHE_CHECK_EQ(f->translator_count, 0);
        RSCACHE_CHECK_EQ(f->trailing_size, 5);
        uint32_t bound = RSCache_Dat2FrameEncodeBound(f);
        uint8_t* out = malloc(bound);
        assert(out);
        uint32_t n = RSCache_Dat2FrameEncode(f, out, bound);
        RSCACHE_CHECK_EQ(n, (uint32_t)sizeof(frame));
        RSCACHE_CHECK(n == sizeof(frame) && memcmp(out, frame, n) == 0);
        free(out);
    }
    RSCache_Dat2FrameFree(f);

    /* With values too. */
    uint8_t valued[] = { 0, 7, 2, 1, 2, 64 + 8, 64 - 3, 0x55, 0x66 };
    f = RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V1, 1, fm, (char*)valued, sizeof(valued));
    RSCACHE_CHECK(f != NULL);
    if( f )
    {
        RSCACHE_CHECK_EQ(f->trailing_size, 2);
        uint8_t out[64];
        uint32_t n = RSCache_Dat2FrameEncode(f, out, sizeof(out));
        RSCACHE_CHECK(n == sizeof(valued) && memcmp(out, valued, n) == 0);
    }
    RSCache_Dat2FrameFree(f);
    RSCache_Dat2FramemapFree(fm);
}

static void
test_f2_v2_range(void)
{
    RSCACHE_TEST_GROUP("F2: frame_v2 refuses a value whose shifted wire value leaves the smart range");
    struct RSCache_Dat2Framemap* fm = framemap(7);
    /* frame_v2: an unused byte, framemap 7, one flag: bone 0 (type 0, shift 2) x = 8 >> 2. */
    uint8_t v2[] = { 0, 0, 7, 1, 1, 64 + 8 };
    struct RSCache_Dat2Frame* f =
        RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V2, 1, fm, (char*)v2, sizeof(v2));
    RSCACHE_CHECK(f != NULL);
    if( f )
    {
        RSCACHE_CHECK_EQ(f->translator_arg_x[0], 2);
        uint8_t out[64];
        uint32_t n = RSCache_Dat2FrameEncodeForm(&RSCACHE_FRAME_V2, f, fm, out, sizeof(out));
        RSCACHE_CHECK(n == sizeof(v2) && memcmp(out, v2, n) == 0);

        /* 5000 << 2 = 20000: past a signed 1-or-2-byte smart (16383). */
        f->translator_arg_x[0] = 5000;
        memset(out, 0xAA, sizeof(out));
        RSCACHE_CHECK_EQ(RSCache_Dat2FrameEncodeForm(&RSCACHE_FRAME_V2, f, fm, out, sizeof(out)), 0u);
        RSCACHE_CHECK_EQ(out[0], 0xAA);
        /* 4095 << 2 = 16380 fits. */
        f->translator_arg_x[0] = 4095;
        RSCACHE_CHECK(RSCache_Dat2FrameEncodeForm(&RSCACHE_FRAME_V2, f, fm, out, sizeof(out)) > 0u);
    }
    RSCache_Dat2FrameFree(f);
    RSCache_Dat2FramemapFree(fm);
}

static void
test_f3_id_from_archive(void)
{
    RSCACHE_TEST_GROUP("F3: the framemap id of a frame file shorter than two bytes is -1");
    uint8_t file[] = { 0x01, 0x02, 0x00 };
    RSCACHE_CHECK_EQ(RSCache_Dat2FramemapIdFromFrameArchive((char*)file, 3), 0x0102);
    RSCACHE_CHECK_EQ(RSCache_Dat2FramemapIdFromFrameArchive((char*)file, 2), 0x0102);
    RSCACHE_CHECK_EQ(RSCache_Dat2FramemapIdFromFrameArchive((char*)file, 1), -1);
    RSCACHE_CHECK_EQ(RSCache_Dat2FramemapIdFromFrameArchive((char*)file, 0), -1);
}

int
main(void)
{
    test_f4_framemap_short();
    test_f1_foreign_frame();
    test_f4_frame_short();
    test_f5_trailing();
    test_f2_v2_range();
    test_f3_id_from_archive();

    if( rscache_test_failures )
    {
        printf("anim-fixes: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("anim-fixes: %d checks passed\n", rscache_test_checks);
    return 0;
}

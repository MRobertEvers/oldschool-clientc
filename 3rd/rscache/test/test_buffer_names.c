/*
 * rsbuffer -- every name checked against the bytes it claims.
 *
 *     make -C 3rd/rscache test
 *
 * The reader/writer names state the bytes on the wire ("The names say the
 * bytes" in src/rsbuffer.h, the scheme of 3rd/rsprot/src/rsprot_buf.h). That is
 * only worth anything if they are true: a `p4_3412` that writes 1,2,3,4 is a
 * lie a reader will act on.
 *
 * So, like rsprot's test/test_buffer_names.c, this file does not round-trip --
 * a round trip passes for any self-consistent encoding, including one whose
 * name is wrong (test_rsbuffer.c covers round trips and width boundaries).
 * Every case pins literal bytes derived from the name alone:
 *
 *   - digits are byte significance in write order, 1 = most significant, so
 *     `_3412` on 0x12345678 must emit 56 78 12 34;
 *   - `_add128` biases the least-significant byte by +128; `_neg` writes -v,
 *     `_sub128` 128 - v; `s` reads the value as signed;
 *   - `smartAorB` is A bytes or B bytes, picked by the first byte's top bit;
 *   - `jstr` ends in 0x00, `strnl` in 0x0A.
 *
 * Each writer is checked by the bytes it emits, each reader by the value it
 * returns from known bytes, and every latching reader by what it does when the
 * bytes run out: returns 0, leaves `position`, sets short_read.
 */

#include "rscache_test.h"

#include <rscache.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint8_t g_mem[64];

static struct RSCache_Buffer
fresh_out(void)
{
    struct RSCache_Buffer b;
    /* Poison, so a writer that emits fewer bytes than its name says is caught
     * by the byte compare as well as by the length. */
    memset(g_mem, 0xEE, sizeof(g_mem));
    RSCache_BufferInit(&b, g_mem, (uint32_t)sizeof(g_mem));
    return b;
}

static struct RSCache_Buffer
fresh_in(
    const uint8_t* bytes,
    int n)
{
    struct RSCache_Buffer b;
    memset(g_mem, 0xEE, sizeof(g_mem));
    if( n > 0 )
        memcpy(g_mem, bytes, (size_t)n);
    RSCache_BufferInit(&b, g_mem, (uint32_t)n);
    return b;
}

/* A writer `fn(&b, value)` must emit exactly the listed bytes. */
#define PUT(fn, value, ...)                                                                        \
    do                                                                                             \
    {                                                                                              \
        static const uint8_t want_[] = { __VA_ARGS__ };                                            \
        struct RSCache_Buffer b_ = fresh_out();                                                    \
        fn(&b_, (value));                                                                          \
        RSCACHE_CHECK_EQ(b_.position, sizeof(want_));                                              \
        RSCACHE_CHECK_BYTES_EQ(g_mem, want_, sizeof(want_));                                       \
    } while( 0 )

/* A reader `fn(&b)` over exactly the listed bytes must return `expected`,
 * consume all of them and not latch. */
#define GET(fn, expected, ...)                                                                     \
    do                                                                                             \
    {                                                                                              \
        static const uint8_t in_[] = { __VA_ARGS__ };                                              \
        struct RSCache_Buffer b_ = fresh_in(in_, (int)sizeof(in_));                                \
        RSCACHE_CHECK_EQ(fn(&b_), (expected));                                                     \
        RSCACHE_CHECK_EQ(b_.position, sizeof(in_));                                                \
        RSCACHE_CHECK(!RSCache_BufferShortRead(&b_));                                              \
    } while( 0 )

/* A latching reader over too few bytes: 0, cursor unmoved, latch set. */
#define SHORT(fn, ...)                                                                             \
    do                                                                                             \
    {                                                                                              \
        static const uint8_t in_[] = { 0x00, __VA_ARGS__ };                                        \
        struct RSCache_Buffer b_ = fresh_in(in_ + 1, (int)sizeof(in_) - 1);                        \
        RSCACHE_CHECK_EQ(fn(&b_), 0);                                                              \
        RSCACHE_CHECK_EQ(b_.position, 0);                                                          \
        RSCACHE_CHECK(RSCache_BufferShortRead(&b_));                                               \
    } while( 0 )

/* The same over no bytes at all. */
#define EMPTY(fn)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        struct RSCache_Buffer b_ = fresh_in(NULL, 0);                                              \
        RSCACHE_CHECK_EQ(fn(&b_), 0);                                                              \
        RSCACHE_CHECK_EQ(b_.position, 0);                                                          \
        RSCACHE_CHECK(RSCache_BufferShortRead(&b_));                                               \
    } while( 0 )

/* Width 1: no order, so the suffix is the transform. 0x12 is 18. */
static void
test_width1(void)
{
    RSCACHE_TEST_GROUP("width 1");
    PUT(p1, 0x12, 0x12);
    PUT(p1s, -2, 0xFE);
    PUT(p1_add128, 0x12, 0x92); /* 18 + 128 */
    PUT(p1_neg, 0x12, 0xEE);    /* -18 & 0xFF */
    PUT(p1_sub128, 0x12, 0x6E); /* 128 - 18 */

    GET(g1, 0xF0, 0xF0);
    GET(g1s, -16, 0xF0);
    GET(g1s, 127, 0x7F);
    EMPTY(g1);
    EMPTY(g1s);
}

/* Width 2: `_12` big-endian, `_21` little-endian; `_add128` on the low byte. */
static void
test_width2(void)
{
    RSCACHE_TEST_GROUP("width 2");
    PUT(p2_12, 0x1234, 0x12, 0x34);
    PUT(p2s_12, -2, 0xFF, 0xFE);
    PUT(p2_21, 0x1234, 0x34, 0x12);
    PUT(p2_12_add128, 0x1234, 0x12, 0xB4);
    PUT(p2_21_add128, 0x1234, 0xB4, 0x12);

    GET(g2_12, 0x1234, 0x12, 0x34);
    GET(g2_12, 0xFFFE, 0xFF, 0xFE);
    GET(g2s_12, -2, 0xFF, 0xFE);
    GET(g2s_12, 0x7FFF, 0x7F, 0xFF);
    SHORT(g2_12, 0x12);
    SHORT(g2s_12, 0xFF);
}

static void
test_width3(void)
{
    RSCACHE_TEST_GROUP("width 3");
    PUT(p3_123, 0x123456, 0x12, 0x34, 0x56);
    GET(g3_123, 0x123456, 0x12, 0x34, 0x56);
    SHORT(g3_123, 0x12, 0x34);
}

static void
test_width4(void)
{
    RSCACHE_TEST_GROUP("width 4");
    PUT(p4_1234, 0x12345678, 0x12, 0x34, 0x56, 0x78);
    PUT(p4_4321, 0x12345678, 0x78, 0x56, 0x34, 0x12);
    PUT(p4_3412, 0x12345678, 0x56, 0x78, 0x12, 0x34);
    PUT(p4_2143, 0x12345678, 0x34, 0x12, 0x78, 0x56);

    GET(g4_1234, 0x12345678, 0x12, 0x34, 0x56, 0x78);
    GET(g4_1234, (int32_t)0xF2345678u, 0xF2, 0x34, 0x56, 0x78);
    SHORT(g4_1234, 0x12, 0x34, 0x56);
}

static void
test_width8_and_float(void)
{
    RSCACHE_TEST_GROUP("width 8 and IEEE");
    PUT(p8_12345678,
        (int64_t)0x0102030405060708LL,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08);
    GET(g8_12345678,
        (int64_t)0xF102030405060708ULL,
        0xF1,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08);
    SHORT(g8_12345678, 0x01, 0x02, 0x03);

    /* 1.0f is 0x3F800000; big-endian on the wire. */
    PUT(p4f_1234, 1.0f, 0x3F, 0x80, 0x00, 0x00);
    {
        static const uint8_t in[] = { 0xC0, 0x49, 0x0F, 0xDB }; /* -pi as float */
        struct RSCache_Buffer b = fresh_in(in, (int)sizeof(in));
        float f = g4f_1234(&b);
        uint32_t bits;
        memcpy(&bits, &f, sizeof(bits));
        RSCACHE_CHECK_EQ(bits, 0xC0490FDBu);
        RSCACHE_CHECK_EQ(b.position, 4);
        RSCACHE_CHECK(!RSCache_BufferShortRead(&b));
    }
    SHORT(g4f_1234, 0x3F, 0x80, 0x00);
}

/* smart1or2: 1 byte when the top bit is clear, else 2 with it set. */
static void
test_smart1or2(void)
{
    RSCACHE_TEST_GROUP("smart1or2");
    PUT(psmart1or2, 0x7F, 0x7F);
    PUT(psmart1or2, 0x80, 0x80, 0x80);
    PUT(psmart1or2, 0x7FFF, 0xFF, 0xFF);
    GET(gsmart1or2, 0x7F, 0x7F);
    GET(gsmart1or2, 0x80, 0x80, 0x80);
    GET(gsmart1or2, 0x7FFF, 0xFF, 0xFF);
    EMPTY(gsmart1or2);
    SHORT(gsmart1or2, 0x80); /* the 2-byte form with one byte left */

    /* `s`: 1 byte is v + 64 over -64..63, else v + 0xC000 in 2 bytes. */
    PUT(psmart1or2s, -64, 0x00);
    PUT(psmart1or2s, 63, 0x7F);
    PUT(psmart1or2s, 64, 0xC0, 0x40);
    PUT(psmart1or2s, -65, 0xBF, 0xBF);
    PUT(psmart1or2s, -16384, 0x80, 0x00);
    PUT(psmart1or2s, 16383, 0xFF, 0xFF);
    GET(gsmart1or2s, -64, 0x00);
    GET(gsmart1or2s, 63, 0x7F);
    GET(gsmart1or2s, 64, 0xC0, 0x40);
    GET(gsmart1or2s, -65, 0xBF, 0xBF);
    GET(gsmart1or2s, -16384, 0x80, 0x00);
    EMPTY(gsmart1or2s);
    SHORT(gsmart1or2s, 0xC0);

    /* `extended`: as many 2-byte 32767 escapes as needed, summed, then the
     * remainder -- which is still written when it is 0. */
    PUT(psmart1or2extended, 5, 0x05);
    PUT(psmart1or2extended, 32767, 0xFF, 0xFF, 0x00);
    PUT(psmart1or2extended, 40000, 0xFF, 0xFF, 0x9C, 0x41); /* 7233 | 0x8000 */
    GET(gsmart1or2extended, 32767, 0xFF, 0xFF, 0x00);
    GET(gsmart1or2extended, 40000, 0xFF, 0xFF, 0x9C, 0x41);
    EMPTY(gsmart1or2extended);
    {
        /* Escape, then nothing: latches (the escape already summed). */
        static const uint8_t in[] = { 0xFF, 0xFF };
        struct RSCache_Buffer b = fresh_in(in, (int)sizeof(in));
        (void)gsmart1or2extended(&b);
        RSCACHE_CHECK(RSCache_BufferShortRead(&b));
    }
}

/* smart2or4: 2 bytes when the top bit is clear, else 4 with it masked off. */
static void
test_smart2or4(void)
{
    RSCACHE_TEST_GROUP("smart2or4");
    PUT(psmart2or4, 0, 0x00, 0x00);
    PUT(psmart2or4, 0x7FFF, 0x7F, 0xFF);
    PUT(psmart2or4, 0x8000, 0x80, 0x00, 0x80, 0x00);
    PUT(psmart2or4, 0x12345678, 0x92, 0x34, 0x56, 0x78);

    /* gsmart2or4: 32767 is an ordinary value (727-era model ids). */
    GET(gsmart2or4, 0x7FFF, 0x7F, 0xFF);
    GET(gsmart2or4, 0x8000, 0x80, 0x00, 0x80, 0x00);
    GET(gsmart2or4, 0x12345678, 0x92, 0x34, 0x56, 0x78);
    EMPTY(gsmart2or4);
    SHORT(gsmart2or4, 0x92, 0x34, 0x56);

    /* gsmart2or4_assert: the same bytes. It asserts instead of latching when
     * no byte is left (not exercised: it aborts), and latches like gsmart2or4
     * once the first byte is there. */
    GET(gsmart2or4_assert, 0x7FFF, 0x7F, 0xFF);
    GET(gsmart2or4_assert, 0x12345678, 0x92, 0x34, 0x56, 0x78);
    SHORT(gsmart2or4_assert, 0x92, 0x34, 0x56);

    /* `null`: the 2-byte 32767 is -1, so 32767 itself takes 4 bytes. */
    PUT(psmart2or4null, -1, 0x7F, 0xFF);
    PUT(psmart2or4null, 32766, 0x7F, 0xFE);
    PUT(psmart2or4null, 32767, 0x80, 0x00, 0x7F, 0xFF);
    GET(gsmart2or4null, -1, 0x7F, 0xFF);
    GET(gsmart2or4null, 32766, 0x7F, 0xFE);
    GET(gsmart2or4null, 32767, 0x80, 0x00, 0x7F, 0xFF);
    EMPTY(gsmart2or4null);
    SHORT(gsmart2or4null, 0x80, 0x00, 0x7F);
}

/* varint2: LEB128, 7 bits a byte, low group first, 0x80 = more follows. */
static void
test_varint2(void)
{
    RSCACHE_TEST_GROUP("varint2");
    PUT(pvarint2, 0, 0x00);
    PUT(pvarint2, 127, 0x7F);
    PUT(pvarint2, 300, 0xAC, 0x02);
    PUT(pvarint2, -1, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F);
    GET(gvarint2, 127, 0x7F);
    GET(gvarint2, 300, 0xAC, 0x02);
    GET(gvarint2, -1, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F);
    {
        /* A continuation byte, then the end: latches. */
        static const uint8_t in[] = { 0xAC };
        struct RSCache_Buffer b = fresh_in(in, (int)sizeof(in));
        (void)gvarint2(&b);
        RSCACHE_CHECK(RSCache_BufferShortRead(&b));
    }
}

static void
check_string_read(
    char* (*fn)(struct RSCache_Buffer*),
    const uint8_t* in,
    int n,
    const char* want,
    uint32_t want_pos,
    bool want_short)
{
    struct RSCache_Buffer b = fresh_in(in, n);
    char* s = fn(&b);
    RSCACHE_CHECK_STR_EQ(s, want);
    RSCACHE_CHECK_EQ(b.position, want_pos);
    RSCACHE_CHECK_EQ(RSCache_BufferShortRead(&b), want_short);
    free(s);
}

/* jstr ends in 0x00, strnl in 0x0A. */
static void
test_strings(void)
{
    RSCACHE_TEST_GROUP("strings");
    {
        static const uint8_t want[] = { 'a', 'b', 0x00 };
        struct RSCache_Buffer b = fresh_out();
        pjstr(&b, "ab");
        RSCACHE_CHECK_EQ(b.position, sizeof(want));
        RSCACHE_CHECK_BYTES_EQ(g_mem, want, sizeof(want));
    }
    {
        static const uint8_t want[] = { 'a', 'b', 0x0A };
        struct RSCache_Buffer b = fresh_out();
        pstrnl(&b, "ab");
        RSCACHE_CHECK_EQ(b.position, sizeof(want));
        RSCACHE_CHECK_BYTES_EQ(g_mem, want, sizeof(want));
    }
    {
        /* NULL writes only the terminator. */
        struct RSCache_Buffer b = fresh_out();
        pjstr(&b, NULL);
        pstrnl(&b, NULL);
        RSCACHE_CHECK_EQ(b.position, 2);
        RSCACHE_CHECK_EQ(g_mem[0], 0x00);
        RSCACHE_CHECK_EQ(g_mem[1], 0x0A);
    }

    {
        /* Each reader stops at its own terminator and only its own. */
        static const uint8_t nul[] = { 'a', '\n', 'b', 0x00, 'z' };
        static const uint8_t nl[] = { 'a', 'c', 'b', 0x0A, 'z' };
        check_string_read(RSCache_BufferGjstr, nul, (int)sizeof(nul), "a\nb", 4, false);
        check_string_read(RSCache_BufferGstrnl, nl, (int)sizeof(nl), "acb", 4, false);
    }
    {
        /* No terminator: the bytes found, and the latch. */
        static const uint8_t in[] = { 'a', 'b' };
        check_string_read(RSCache_BufferGjstr, in, (int)sizeof(in), "ab", 2, true);
        check_string_read(RSCache_BufferGstrnl, in, (int)sizeof(in), "ab", 2, true);
    }
    {
        /* The macros are the functions. */
        static const uint8_t in[] = { 'x', 0x00, 'y', 0x0A };
        struct RSCache_Buffer b = fresh_in(in, (int)sizeof(in));
        char* x = gjstr(&b);
        char* y = gstrnl(&b);
        RSCACHE_CHECK_STR_EQ(x, "x");
        RSCACHE_CHECK_STR_EQ(y, "y");
        RSCACHE_CHECK_EQ(b.position, 4);
        free(x);
        free(y);
    }
}

/* data: raw bytes, forward. params: count, then kind, 3-byte key, value. */
static void
test_data_and_params(void)
{
    RSCACHE_TEST_GROUP("data and params");
    {
        static const uint8_t src[] = { 0x01, 0x02, 0x03 };
        struct RSCache_Buffer b = fresh_out();
        pdata(&b, src, 3);
        RSCACHE_CHECK_EQ(b.position, 3);
        RSCACHE_CHECK_BYTES_EQ(g_mem, src, 3);
    }
    {
        static const uint8_t in[] = { 0x0A, 0x0B, 0x0C, 0x0D };
        char out[4] = { 0 };
        struct RSCache_Buffer b = fresh_in(in, (int)sizeof(in));
        RSCACHE_CHECK_EQ(gdata(&b, out, (int)sizeof(out), 3), 3);
        RSCACHE_CHECK_EQ(b.position, 3);
        RSCACHE_CHECK_BYTES_EQ(out, in, 3);
    }
    {
        static const uint8_t want[] = {
            0x02,                                     /* count */
            RSCACHE_PARAM_INT,    0x01, 0x02, 0x03,   /* kind, key 0x010203 */
            0x0A, 0x0B, 0x0C, 0x0D,                   /* p4_1234 */
            RSCACHE_PARAM_STRING, 0x04, 0x05, 0x06,   /* kind, key 0x040506 */
            'h',  'i',  0x00,                         /* pjstr */
        };
        int keys[2] = { 0x010203, 0x040506 };
        int ival = 0x0A0B0C0D;
        char sval[] = "hi";
        void* values[2] = { &ival, sval };
        uint8_t kinds[2] = { RSCACHE_PARAM_INT, RSCACHE_PARAM_STRING };
        struct RSCache_Params params = { keys, values, kinds, 2, 2 };
        struct RSCache_Buffer b = fresh_out();
        pparams(&b, &params, RSCACHE_PARAM_KEY_U24);
        RSCACHE_CHECK_EQ(b.position, sizeof(want));
        RSCACHE_CHECK_BYTES_EQ(g_mem, want, sizeof(want));
        RSCACHE_CHECK_EQ(RSCache_BufferParamsBound(&params, RSCACHE_PARAM_KEY_U24), sizeof(want));

        struct RSCache_Params got = { 0 };
        struct RSCache_Buffer r = fresh_in(want, (int)sizeof(want));
        gparams(&r, &got, RSCACHE_PARAM_KEY_U24);
        RSCACHE_CHECK_EQ(got.count, 2);
        RSCACHE_CHECK_EQ(r.position, sizeof(want));
        if( got.count == 2 )
        {
            RSCACHE_CHECK_EQ(got.keys[0], 0x010203);
            RSCACHE_CHECK_EQ(got.kinds[0], RSCACHE_PARAM_INT);
            RSCACHE_CHECK_EQ(*(int*)got.values[0], 0x0A0B0C0D);
            RSCACHE_CHECK_EQ(got.keys[1], 0x040506);
            RSCACHE_CHECK_EQ(got.kinds[1], RSCACHE_PARAM_STRING);
            RSCACHE_CHECK_STR_EQ((char*)got.values[1], "hi");
        }
        for( int i = 0; i < got.count; i++ )
            free(got.values[i]);
        free(got.keys);
        free(got.values);
        free(got.kinds);
    }
}

/* `_at`: the same bytes through a raw pointer and an offset cursor. */
static void
test_at(void)
{
    RSCACHE_TEST_GROUP("_at");
    uint8_t mem[16];
    int off = 0;
    memset(mem, 0xEE, sizeof(mem));
    p1_at(mem, &off, 0x12);
    p2_12_at(mem, &off, 0x3456);
    p4_1234_at(mem, &off, 0x789ABCDE);
    psmart1or2s_at(mem, &off, 5);   /* 1 byte: 5 + 64 */
    psmart1or2s_at(mem, &off, -65); /* 2 bytes: -65 + 0xC000 */
    {
        static const uint8_t want[] = { 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0x45, 0xBF, 0xBF };
        RSCACHE_CHECK_EQ(off, (int)sizeof(want));
        RSCACHE_CHECK_BYTES_EQ(mem, want, sizeof(want));
    }
    off = 0;
    RSCACHE_CHECK_EQ(g1_at(mem, &off), 0x12);
    RSCACHE_CHECK_EQ(g2_12_at(mem, &off), 0x3456);
    RSCACHE_CHECK_EQ(g4_1234_at(mem, &off), 0x789ABCDE);
    RSCACHE_CHECK_EQ(gsmart1or2s_at(mem, &off), 5);
    RSCACHE_CHECK_EQ(gsmart1or2s_at(mem, &off), -65);
    RSCACHE_CHECK_EQ(off, 10);
}

/* The latch is sticky: a later successful read does not clear it. */
static void
test_latch_sticky(void)
{
    RSCACHE_TEST_GROUP("latch");
    static const uint8_t in[] = { 0x12 };
    struct RSCache_Buffer b = fresh_in(in, (int)sizeof(in));
    RSCACHE_CHECK_EQ(g2_12(&b), 0);
    RSCACHE_CHECK(RSCache_BufferShortRead(&b));
    RSCACHE_CHECK_EQ(g1(&b), 0x12);
    RSCACHE_CHECK(RSCache_BufferShortRead(&b));
    RSCache_BufferClearShortRead(&b);
    RSCACHE_CHECK(!RSCache_BufferShortRead(&b));
}

int
main(void)
{
    test_width1();
    test_width2();
    test_width3();
    test_width4();
    test_width8_and_float();
    test_smart1or2();
    test_smart2or4();
    test_varint2();
    test_strings();
    test_data_and_params();
    test_at();
    test_latch_sticky();
    return rscache_test_report("buffer names");
}

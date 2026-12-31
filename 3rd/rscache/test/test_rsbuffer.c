/*
 * rsbuffer unit tests.
 *
 * Two things are checked for every codec:
 *
 *  1. **Round-trip** — g(p(v)) == v across the boundaries of each encoding's
 *     representable range.
 *  2. **Width and bytes** — p emits exactly the byte sequence the reader's
 *     width discriminator expects. This is where the bugs actually live: a
 *     smart-encoding writer that picks the wrong width still round-trips
 *     through its own reader in isolation, but corrupts every field after it in
 *     a real record.
 */

#include "rscache_test.h"

#include <rscache.h>

#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

static void
rewind_for_read(struct RSCache_Buffer* buffer)
{
    /* An owned buffer's `position` is the written length; `size` is only the
     * allocation. Clamp size to the payload so the readers' end-of-buffer
     * guards fire at the real end rather than into uninitialised slack. */
    buffer->size = buffer->position;
    buffer->position = 0;
}

static void
test_fixed_width(void)
{
    RSCACHE_TEST_GROUP("fixed width p/g pairs");

    static const int u8_cases[] = { 0, 1, 127, 128, 254, 255 };
    for( size_t i = 0; i < sizeof(u8_cases) / sizeof(u8_cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        p1(&buf, u8_cases[i]);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 1);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(g1(&buf), u8_cases[i]);
        RSCache_BufferRelease(&buf);
    }

    static const int s8_cases[] = { -128, -1, 0, 1, 127 };
    for( size_t i = 0; i < sizeof(s8_cases) / sizeof(s8_cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        p1s(&buf, s8_cases[i]);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 1);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(g1s(&buf), s8_cases[i]);
        RSCache_BufferRelease(&buf);
    }

    static const int u16_cases[] = { 0, 1, 255, 256, 32767, 32768, 65535 };
    for( size_t i = 0; i < sizeof(u16_cases) / sizeof(u16_cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        p2_12(&buf, u16_cases[i]);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 2);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(g2_12(&buf), u16_cases[i]);
        RSCache_BufferRelease(&buf);
    }

    static const int s16_cases[] = { -32768, -1, 0, 1, 32767 };
    for( size_t i = 0; i < sizeof(s16_cases) / sizeof(s16_cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        p2s_12(&buf, s16_cases[i]);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 2);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(g2s_12(&buf), s16_cases[i]);
        RSCache_BufferRelease(&buf);
    }

    static const int u24_cases[] = { 0, 1, 65535, 65536, 0xFFFFFF };
    for( size_t i = 0; i < sizeof(u24_cases) / sizeof(u24_cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        p3_123(&buf, u24_cases[i]);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 3);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(g3_123(&buf), u24_cases[i]);
        RSCache_BufferRelease(&buf);
    }

    static const int s32_cases[] = { -2147483647 - 1, -1, 0, 1, 2147483647 };
    for( size_t i = 0; i < sizeof(s32_cases) / sizeof(s32_cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        p4_1234(&buf, s32_cases[i]);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 4);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(g4_1234(&buf), s32_cases[i]);
        RSCache_BufferRelease(&buf);
    }

    static const int64_t s64_cases[] = { INT64_MIN, -1, 0, 1, INT64_MAX };
    for( size_t i = 0; i < sizeof(s64_cases) / sizeof(s64_cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        p8_12345678(&buf, s64_cases[i]);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 8);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(g8_12345678(&buf), s64_cases[i]);
        RSCache_BufferRelease(&buf);
    }

    /* Big-endian byte order, spelled out. */
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        p4_1234(&buf, 0x01020304);
        static const unsigned char want[] = { 0x01, 0x02, 0x03, 0x04 };
        RSCACHE_CHECK_BYTES_EQ(buf.data, want, 4);
        RSCache_BufferRelease(&buf);
    }
}

static void
test_float(void)
{
    RSCACHE_TEST_GROUP("float");

    static const float cases[] = { 0.0f, 1.0f, -1.0f, 0.5f, 3.14159f, -1234.5f };
    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        p4f_1234(&buf, cases[i]);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 4);
        rewind_for_read(&buf);
        float got = g4f_1234(&buf);
        /* Bit-exact: the codec is a memcpy of the IEEE-754 pattern, so any
         * difference at all is a byte-order or width bug, not rounding. */
        RSCACHE_CHECK(memcmp(&got, &cases[i], sizeof(float)) == 0);
        RSCache_BufferRelease(&buf);
    }
}

static void
test_usmart(void)
{
    RSCACHE_TEST_GROUP("smart2or4 (u16 / u31)");

    struct
    {
        int value;
        uint32_t width;
    } cases[] = {
        { 0, 2 }, { 1, 2 }, { 0x7FFE, 2 }, { 0x7FFF, 2 },
        /* 0x8000 cannot use the 2-byte form: its high byte would set the
         * discriminator bit and be read back as a 4-byte value. */
        { 0x8000, 4 },
        { 0xFFFF, 4 },
        { 0x7FFFFFFF, 4 },
    };

    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        psmart2or4(&buf, cases[i].value);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), cases[i].width);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(gsmart2or4_assert(&buf), cases[i].value);
        RSCache_BufferRelease(&buf);
    }
}

static void
test_bigsmart(void)
{
    RSCACHE_TEST_GROUP("smart2or4null (u16 with -1 escape / u31)");

    struct
    {
        int value;
        uint32_t width;
    } cases[] = {
        { -1, 2 },   /* the reserved 2-byte 32767 */
        { 0, 2 },   { 1, 2 },     { 32766, 2 },
        /* 32767 must NOT use the 2-byte form — that encoding means -1. */
        { 32767, 4 },
        { 32768, 4 }, { 0x7FFFFFFF, 4 },
    };

    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        psmart2or4null(&buf, cases[i].value);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), cases[i].width);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(gsmart2or4null(&buf), cases[i].value);
        RSCache_BufferRelease(&buf);
    }

    /* -1 is exactly the two bytes 0x7F 0xFF. */
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        psmart2or4null(&buf, -1);
        static const unsigned char want[] = { 0x7F, 0xFF };
        RSCACHE_CHECK_BYTES_EQ(buf.data, want, 2);
        RSCache_BufferRelease(&buf);
    }
}

static void
test_shortsmart(void)
{
    RSCACHE_TEST_GROUP("smart1or2s / smart1or2");

    struct
    {
        int value;
        uint32_t width;
    } signed_cases[] = {
        { -64, 1 }, { -1, 1 }, { 0, 1 },     { 63, 1 },
        { -65, 2 }, { 64, 2 }, { -16384, 2 }, { 16383, 2 },
    };
    for( size_t i = 0; i < sizeof(signed_cases) / sizeof(signed_cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        psmart1or2s(&buf, signed_cases[i].value);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), signed_cases[i].width);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(gsmart1or2s(&buf), signed_cases[i].value);
        RSCache_BufferRelease(&buf);
    }

    struct
    {
        int value;
        uint32_t width;
    } unsigned_cases[] = {
        { 0, 1 }, { 1, 1 }, { 127, 1 }, { 128, 2 }, { 255, 2 }, { 32767, 2 },
    };
    for( size_t i = 0; i < sizeof(unsigned_cases) / sizeof(unsigned_cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        psmart1or2(&buf, unsigned_cases[i].value);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), unsigned_cases[i].width);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(gsmart1or2(&buf), unsigned_cases[i].value);
        RSCache_BufferRelease(&buf);
    }

    /* Raw-cursor variant must agree with the buffer variant byte for byte. */
    for( size_t i = 0; i < sizeof(signed_cases) / sizeof(signed_cases[0]); i++ )
    {
        uint8_t raw[4] = { 0 };
        int write_off = 0;
        psmart1or2s_at(raw, &write_off, signed_cases[i].value);
        RSCACHE_CHECK_EQ(write_off, (int)signed_cases[i].width);

        int read_off = 0;
        RSCACHE_CHECK_EQ(gsmart1or2s_at(raw, &read_off), signed_cases[i].value);
        RSCACHE_CHECK_EQ(read_off, write_off);
    }
}

static void
test_uintsmartshortcompat(void)
{
    RSCACHE_TEST_GROUP("smart1or2extended (32767-escape runs)");

    static const int cases[] = { 0, 1, 127, 128, 32766, 32767, 32768, 65533, 65534, 100000 };
    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        psmart1or2extended(&buf, cases[i]);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(gsmart1or2extended(&buf), cases[i]);
        RSCache_BufferRelease(&buf);
    }

    /* An exact multiple of the escape still needs the trailing remainder, or the
     * reader would keep consuming into the next field. */
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        psmart1or2extended(&buf, 32767);
        p2_12(&buf, 0x1234); /* a following field the reader must not eat */
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(gsmart1or2extended(&buf), 32767);
        RSCACHE_CHECK_EQ(g2_12(&buf), 0x1234);
        RSCache_BufferRelease(&buf);
    }
}

static void
test_varint2(void)
{
    RSCACHE_TEST_GROUP("varint2 (LEB128, low group first)");

    struct
    {
        int value;
        uint32_t width;
    } cases[] = {
        { 0, 1 },        { 1, 1 },      { 127, 1 },     { 128, 2 },
        { 16383, 2 },    { 16384, 3 },  { 0x7FFFFFFF, 5 },
        /* Negative round-trips through the full five groups. */
        { -1, 5 },
    };

    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        pvarint2(&buf, cases[i].value);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), cases[i].width);
        rewind_for_read(&buf);
        RSCACHE_CHECK_EQ(gvarint2(&buf), cases[i].value);
        RSCache_BufferRelease(&buf);
    }

    /* 128 is 0x80 0x01: low seven bits first, continuation bit on the first. */
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        pvarint2(&buf, 128);
        static const unsigned char want[] = { 0x80, 0x01 };
        RSCACHE_CHECK_BYTES_EQ(buf.data, want, 2);
        RSCache_BufferRelease(&buf);
    }
}

static void
test_strings(void)
{
    RSCACHE_TEST_GROUP("pjstr / pstrnl / gjstr / gstrnl");

    static const char* cases[] = {
        "", "a", "Resign", "Offer draw", "A longer string with spaces and 0123456789",
        "punctuation !\"&:`}~"
    };

    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        pjstr(&buf, cases[i]);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), strlen(cases[i]) + 1);
        rewind_for_read(&buf);
        char* got = gjstr(&buf);
        RSCACHE_CHECK_STR_EQ(got, cases[i]);
        free(got);
        RSCache_BufferRelease(&buf);
    }

    /* Newline terminator variant. */
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        pstrnl(&buf, "old era");
        RSCACHE_CHECK_EQ(buf.data[buf.position - 1], 0x0A);
        rewind_for_read(&buf);
        char* got = gstrnl(&buf);
        RSCACHE_CHECK_STR_EQ(got, "old era");
        free(got);
        RSCache_BufferRelease(&buf);
    }

    /* Byte transparency both ways: pjstr writes the bytes unchanged, and
     * gjstr reads them back unchanged — including the 0x80..0x9F range. */
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        static const char high[] = { (char)0x80, (char)0x95, (char)0x99, 'a', ' ', 0 };
        pjstr(&buf, high);
        static const unsigned char want[] = { 0x80, 0x95, 0x99, 'a', ' ', 0x00 };
        RSCACHE_CHECK_BYTES_EQ(buf.data, want, 6);
        rewind_for_read(&buf);
        char* got = gjstr(&buf);
        RSCACHE_CHECK(got != NULL);
        RSCACHE_CHECK_EQ(strlen(got), 5);
        RSCACHE_CHECK_BYTES_EQ((const unsigned char*)got, want, 5);
        free(got);
        RSCache_BufferRelease(&buf);
    }

    /* Every non-NUL byte survives write-then-read for the null terminator. */
    for( int b = 0x01; b <= 0xFF; b++ )
    {
        char one[2] = { (char)b, 0 };
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        pjstr(&buf, one);
        rewind_for_read(&buf);
        char* got = gjstr(&buf);
        RSCACHE_CHECK(got != NULL);
        RSCACHE_CHECK_EQ((unsigned char)got[0], b);
        RSCACHE_CHECK_EQ(got[1], 0);
        free(got);
        RSCache_BufferRelease(&buf);
    }

    /* Same sweep for the newline terminator; skip 0x0A (it *is* the stop). */
    for( int b = 0x01; b <= 0xFF; b++ )
    {
        if( b == 0x0A )
            continue;
        char one[2] = { (char)b, 0 };
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        pstrnl(&buf, one);
        rewind_for_read(&buf);
        char* got = gstrnl(&buf);
        RSCACHE_CHECK(got != NULL);
        RSCACHE_CHECK_EQ((unsigned char)got[0], b);
        RSCACHE_CHECK_EQ(got[1], 0);
        free(got);
        RSCache_BufferRelease(&buf);
    }

    /* Two consecutive strings must not run together. */
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 0);
        pjstr(&buf, "first");
        pjstr(&buf, "second");
        rewind_for_read(&buf);
        char* first = gjstr(&buf);
        char* second = gjstr(&buf);
        RSCACHE_CHECK_STR_EQ(first, "first");
        RSCACHE_CHECK_STR_EQ(second, "second");
        free(first);
        free(second);
        RSCache_BufferRelease(&buf);
    }
}

static void
test_cp1252(void)
{
    RSCACHE_TEST_GROUP("cp1252 <-> utf8");

    /* All non-NUL byte values survive ToUtf8 then Utf8ToCp1252. */
    {
        /* Skip the embedded NUL: strlen would stop. Test 0x01..0xFF as a string. */
        char mid[256];
        for( int i = 0; i < 255; i++ )
            mid[i] = (char)(i + 1);
        mid[255] = 0;

        char utf8[1024];
        int n = RSCache_Cp1252ToUtf8(mid, utf8, (int)sizeof(utf8));
        RSCACHE_CHECK(n > 0);
        RSCACHE_CHECK_EQ(utf8[n], 0);

        char back[256];
        int m = RSCache_Utf8ToCp1252(utf8, back, (int)sizeof(back));
        RSCACHE_CHECK_EQ(m, 255);
        RSCACHE_CHECK_BYTES_EQ((const unsigned char*)back, (const unsigned char*)mid, 255);
    }

    /* Spot-check known mappings. */
    {
        char utf8[16];
        int n;

        n = RSCache_Cp1252ToUtf8("\x80", utf8, (int)sizeof(utf8));
        RSCACHE_CHECK_EQ(n, 3);
        RSCACHE_CHECK_BYTES_EQ(
            (const unsigned char*)utf8, (const unsigned char*)"\xE2\x82\xAC", 3);

        n = RSCache_Cp1252ToUtf8("\x93", utf8, (int)sizeof(utf8));
        RSCACHE_CHECK_EQ(n, 3);
        RSCACHE_CHECK_BYTES_EQ(
            (const unsigned char*)utf8, (const unsigned char*)"\xE2\x80\x9C", 3);

        n = RSCache_Cp1252ToUtf8("\xA3", utf8, (int)sizeof(utf8));
        RSCACHE_CHECK_EQ(n, 2);
        RSCACHE_CHECK_BYTES_EQ(
            (const unsigned char*)utf8, (const unsigned char*)"\xC2\xA3", 2);

        n = RSCache_Cp1252ToUtf8("ABC", utf8, (int)sizeof(utf8));
        RSCACHE_CHECK_EQ(n, 3);
        RSCACHE_CHECK_STR_EQ(utf8, "ABC");
    }

    /* Truncation: returns needed length without overrunning dst. */
    {
        char tiny[4];
        memset(tiny, 0xAA, sizeof(tiny));
        int n = RSCache_Cp1252ToUtf8("\x80\x80", tiny, 4);
        RSCACHE_CHECK_EQ(n, 6); /* two 3-byte sequences */
        RSCACHE_CHECK_EQ(tiny[3], 0); /* always NUL-terminated when dst_size > 0 */
        /* Only the first codepoint fits (3 bytes + NUL). */
        RSCACHE_CHECK_BYTES_EQ(
            (const unsigned char*)tiny, (const unsigned char*)"\xE2\x82\xAC", 3);
    }

    /* dst_size == 0: measure only. */
    {
        int n = RSCache_Cp1252ToUtf8("\x80", NULL, 0);
        RSCACHE_CHECK_EQ(n, 3);
    }
}

static void
test_params(void)
{
    RSCACHE_TEST_GROUP("params");

    int int_values[] = { 42, -7, 0x00ABCDEF };
    char str_value[] = "param string";

    int64_t long_value = 0x1122334455667788LL;

    struct RSCache_Params src = { 0 };
    int keys[] = { 1, 0x00FFFFFF, 999, 12345, 77 };
    void* values[] = {
        &int_values[0], str_value, &int_values[1], &int_values[2], &long_value
    };
    uint8_t kinds[] = {
        RSCACHE_PARAM_INT,
        RSCACHE_PARAM_STRING,
        RSCACHE_PARAM_INT,
        RSCACHE_PARAM_INT,
        RSCACHE_PARAM_LONG,
    };
    src.keys = keys;
    src.values = values;
    src.kinds = kinds;
    src.count = 5;
    src.capacity = 5;

    struct RSCache_Buffer buf;
    RSCache_BufferInitAlloc(&buf, 0);
    pparams(&buf, &src, RSCACHE_PARAM_KEY_U24);
    rewind_for_read(&buf);

    struct RSCache_Params got = { 0 };
    gparams(&buf, &got, RSCACHE_PARAM_KEY_U24);

    RSCACHE_CHECK_EQ(got.count, src.count);
    if( got.count == src.count )
    {
        for( int i = 0; i < got.count; i++ )
        {
            RSCACHE_CHECK_EQ(got.keys[i], src.keys[i]);
            RSCACHE_CHECK_EQ(got.kinds[i], src.kinds[i]);
            if( src.kinds[i] == RSCACHE_PARAM_STRING )
                RSCACHE_CHECK_STR_EQ((const char*)got.values[i], (const char*)src.values[i]);
            else if( src.kinds[i] == RSCACHE_PARAM_LONG )
                RSCACHE_CHECK_EQ(*(int64_t*)got.values[i], *(int64_t*)src.values[i]);
            else
                RSCACHE_CHECK_EQ(*(int*)got.values[i], *(int*)src.values[i]);
        }
    }

    for( int i = 0; i < got.count; i++ )
        free(got.values[i]);
    free(got.keys);
    free(got.values);
    free(got.kinds);
    RSCache_BufferRelease(&buf);

    /* Empty param set is a single zero byte. */
    {
        struct RSCache_Buffer empty;
        RSCache_BufferInitAlloc(&empty, 0);
        struct RSCache_Params none = { 0 };
        pparams(&empty, &none, RSCACHE_PARAM_KEY_U24);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&empty), 1);
        RSCACHE_CHECK_EQ(empty.data[0], 0);
        RSCache_BufferRelease(&empty);
    }

    /* The key width is the form's: a 4-byte key round-trips through a U32
     * form, one byte more per entry than the U24 bytes, and the kind byte is
     * the same. */
    {
        int wide_keys[] = { 0x01000001, 7 };
        int wide_ints[] = { 42, -3 };
        void* wide_values[] = { &wide_ints[0], &wide_ints[1] };
        uint8_t wide_kinds[] = { RSCACHE_PARAM_INT, RSCACHE_PARAM_INT };
        struct RSCache_Params wide = { 0 };
        struct RSCache_Params back = { 0 };
        struct RSCache_Buffer wb;

        wide.keys = wide_keys;
        wide.values = wide_values;
        wide.kinds = wide_kinds;
        wide.count = 2;
        wide.capacity = 2;
        RSCache_BufferInitAlloc(&wb, 0);
        pparams(&wb, &wide, RSCACHE_PARAM_KEY_U32);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&wb), 1 + 2 * (1 + 4 + 4));
        RSCACHE_CHECK_EQ(RSCache_BufferParamsBound(&wide, RSCACHE_PARAM_KEY_U32),
                         RSCache_BufferLength(&wb));
        RSCACHE_CHECK_EQ(wb.data[1], RSCACHE_PARAM_INT);
        RSCACHE_CHECK_EQ(wb.data[2], 0x01);
        rewind_for_read(&wb);
        gparams(&wb, &back, RSCACHE_PARAM_KEY_U32);
        RSCACHE_CHECK_EQ(back.count, 2);
        if( back.count == 2 )
        {
            RSCACHE_CHECK_EQ(back.keys[0], 0x01000001);
            RSCACHE_CHECK_EQ(back.keys[1], 7);
            RSCACHE_CHECK_EQ(*(int*)back.values[0], 42);
            RSCACHE_CHECK_EQ(*(int*)back.values[1], -3);
        }
        for( int i = 0; i < back.count; i++ )
            free(back.values[i]);
        free(back.keys);
        free(back.values);
        free(back.kinds);
        RSCache_BufferRelease(&wb);

        /* A 3-byte form refuses a key it cannot state, in every build. */
        {
            pid_t pid = fork();

            if( pid == 0 )
            {
                struct RSCache_Buffer nb;

                freopen("/dev/null", "w", stderr);
                RSCache_BufferInitAlloc(&nb, 0);
                pparams(&nb, &wide, RSCACHE_PARAM_KEY_U24);
                _exit(0);
            }
            else
            {
                int status = 0;

                waitpid(pid, &status, 0);
                RSCACHE_CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
            }
        }
    }
}

static void
test_ownership(void)
{
    RSCACHE_TEST_GROUP("ownership and growth");

    /* An owned buffer grows well past its initial capacity. */
    {
        struct RSCache_Buffer buf;
        RSCACHE_CHECK(RSCache_BufferInitAlloc(&buf, 4));
        for( int i = 0; i < 10000; i++ )
            p1(&buf, i & 0xff);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 10000);
        RSCACHE_CHECK(buf.size >= 10000);

        bool contents_ok = true;
        for( int i = 0; i < 10000; i++ )
        {
            if( buf.data[i] != (uint8_t)(i & 0xff) )
            {
                contents_ok = false;
                break;
            }
        }
        RSCACHE_CHECK(contents_ok);
        RSCache_BufferRelease(&buf);
        RSCACHE_CHECK(buf.data == NULL);
    }

    /* Detach hands over the payload length, not the allocation. */
    {
        struct RSCache_Buffer buf;
        RSCache_BufferInitAlloc(&buf, 1024);
        p4_1234(&buf, 0xDEADBEEF);
        uint32_t size = 0;
        uint8_t* data = RSCache_BufferDetach(&buf, &size);
        RSCACHE_CHECK(data != NULL);
        RSCACHE_CHECK_EQ(size, 4);
        RSCACHE_CHECK(buf.data == NULL);
        RSCACHE_CHECK_EQ(buf.owns_data, false);
        free(data);
    }

    /* Detaching a borrowed buffer is refused rather than handing out memory the
     * buffer does not own. */
    {
        uint8_t storage[8] = { 0 };
        struct RSCache_Buffer buf;
        RSCache_BufferInit(&buf, storage, sizeof(storage));
        p1(&buf, 1);
        uint32_t size = 123;
        RSCACHE_CHECK(RSCache_BufferDetach(&buf, &size) == NULL);
        RSCACHE_CHECK_EQ(size, 0);
    }

    /* Borrowed buffers keep their fixed capacity: Ensure reports no room rather
     * than reallocating caller memory. */
    {
        uint8_t storage[4] = { 0 };
        struct RSCache_Buffer buf;
        RSCache_BufferInit(&buf, storage, sizeof(storage));
        RSCACHE_CHECK(RSCache_BufferEnsure(&buf, 4));
        RSCACHE_CHECK(!RSCache_BufferEnsure(&buf, 5));
        RSCACHE_CHECK(buf.data == storage);
    }

    /* A designated initialiser that predates the ownership field still yields a
     * borrowed buffer — this is how the net stack and every decoder build one. */
    {
        uint8_t storage[4] = { 0xAA, 0xBB, 0xCC, 0xDD };
        struct RSCache_Buffer buf = { .data = storage, .size = 4, .position = 0 };
        RSCACHE_CHECK_EQ(buf.owns_data, false);
        RSCACHE_CHECK_EQ(g2_12(&buf), 0xAABB);
        RSCACHE_CHECK(!RSCache_BufferEnsure(&buf, 3));
    }

    /* Remaining / Length agree with the cursor. */
    {
        uint8_t storage[8] = { 0 };
        struct RSCache_Buffer buf;
        RSCache_BufferInit(&buf, storage, sizeof(storage));
        RSCACHE_CHECK_EQ(RSCache_BufferRemaining(&buf), 8);
        g4_1234(&buf);
        RSCACHE_CHECK_EQ(RSCache_BufferRemaining(&buf), 4);
        RSCACHE_CHECK_EQ(RSCache_BufferLength(&buf), 4);
        g4_1234(&buf);
        RSCACHE_CHECK_EQ(RSCache_BufferRemaining(&buf), 0);
        /* Reading past the end yields 0 without moving the cursor. */
        RSCACHE_CHECK_EQ(g4_1234(&buf), 0);
        RSCACHE_CHECK_EQ(buf.position, 8);
    }

    /* pwrite of nothing is a no-op, including on a zero-capacity buffer. */
    {
        struct RSCache_Buffer buf = { 0 };
        pdata(&buf, NULL, 0);
        RSCACHE_CHECK_EQ(buf.position, 0);
    }
}

static void
test_mixed_record(void)
{
    RSCACHE_TEST_GROUP("mixed record");

    /* A miniature opcode-stream record, the shape every config encoder emits:
     * interleaved widths terminated by a zero opcode. Catches cursor drift that
     * per-codec tests cannot see. */
    struct RSCache_Buffer buf;
    RSCache_BufferInitAlloc(&buf, 0);

    p1(&buf, 1);
    psmart2or4null(&buf, 40000);
    p1(&buf, 2);
    pjstr(&buf, "Ring of stone");
    p1(&buf, 3);
    psmart1or2s(&buf, -300);
    p1(&buf, 4);
    p2_12(&buf, 65535);
    p1(&buf, 5);
    psmart1or2(&buf, 12);
    p1(&buf, 0);

    rewind_for_read(&buf);

    RSCACHE_CHECK_EQ(g1(&buf), 1);
    RSCACHE_CHECK_EQ(gsmart2or4null(&buf), 40000);
    RSCACHE_CHECK_EQ(g1(&buf), 2);
    char* name = gjstr(&buf);
    RSCACHE_CHECK_STR_EQ(name, "Ring of stone");
    free(name);
    RSCACHE_CHECK_EQ(g1(&buf), 3);
    RSCACHE_CHECK_EQ(gsmart1or2s(&buf), -300);
    RSCACHE_CHECK_EQ(g1(&buf), 4);
    RSCACHE_CHECK_EQ(g2_12(&buf), 65535);
    RSCACHE_CHECK_EQ(g1(&buf), 5);
    RSCACHE_CHECK_EQ(gsmart1or2(&buf), 12);
    RSCACHE_CHECK_EQ(g1(&buf), 0);
    /* Exact consumption: the encoder wrote precisely what the decoder read. */
    RSCACHE_CHECK_EQ(buf.position, buf.size);

    RSCache_BufferRelease(&buf);
}

/* A borrowed buffer of `size` bytes over `backing`, whose bytes past `size` are
 * a poison value: a reader that looks past the end sees non-zero data, so a
 * zero result proves it stopped at `size` rather than read the poison. */
static void
short_buffer(
    struct RSCache_Buffer* buf,
    uint8_t* backing,
    uint32_t backing_size,
    const uint8_t* bytes,
    uint32_t size)
{
    memset(backing, 0xff, backing_size);
    if( size > 0 )
        memcpy(backing, bytes, size);
    RSCache_BufferInit(buf, backing, size);
}

static void
test_short_read(void)
{
    RSCACHE_TEST_GROUP("short read latch");

    uint8_t backing[16];
    struct RSCache_Buffer buf;

    /* Fresh buffers start unlatched, both modes. */
    short_buffer(&buf, backing, sizeof(backing), NULL, 0);
    RSCACHE_CHECK(!RSCache_BufferShortRead(&buf));
    {
        struct RSCache_Buffer owned;
        RSCache_BufferInitAlloc(&owned, 0);
        RSCACHE_CHECK(!RSCache_BufferShortRead(&owned));
        RSCache_BufferRelease(&owned);
    }
    {
        struct RSCache_Buffer designated = { .data = backing, .size = 0, .position = 0 };
        RSCACHE_CHECK(!RSCache_BufferShortRead(&designated));
    }

    /* An exact read-through does not latch. */
    {
        static const uint8_t bytes[] = { 1, 0, 2, 0, 0, 3, 0, 0, 0, 4 };
        short_buffer(&buf, backing, sizeof(backing), bytes, sizeof(bytes));
        RSCACHE_CHECK_EQ(g1(&buf), 1);
        RSCACHE_CHECK_EQ(g2_12(&buf), 2);
        RSCACHE_CHECK_EQ(g3_123(&buf), 3);
        RSCACHE_CHECK_EQ(g4_1234(&buf), 4);
        RSCACHE_CHECK_EQ(buf.position, buf.size);
        RSCACHE_CHECK(!RSCache_BufferShortRead(&buf));
    }

    /* Each fixed-width read: returns 0, does not advance, latches. One byte
     * short of each width so the poison would be read by an unguarded reader. */
    {
        static const uint8_t bytes[] = { 0x7f, 0x7f, 0x7f };
        struct
        {
            const char* name;
            uint32_t size;
            int which;
        } cases[] = {
            { "g1", 0, 1 },      { "g1s", 0, 2 },         { "g2_12", 1, 3 },
            { "g2s_12", 1, 4 },  { "g3_123", 2, 5 },      { "g4_1234", 3, 6 },
            { "g8_12345678", 3, 7 }, { "g4f_1234", 3, 8 },
        };
        for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
        {
            short_buffer(&buf, backing, sizeof(backing), bytes, cases[i].size);
            long long got = -1;
            switch( cases[i].which )
            {
            case 1: got = g1(&buf); break;
            case 2: got = g1s(&buf); break;
            case 3: got = g2_12(&buf); break;
            case 4: got = g2s_12(&buf); break;
            case 5: got = g3_123(&buf); break;
            case 6: got = g4_1234(&buf); break;
            case 7: got = g8_12345678(&buf); break;
            case 8: got = (long long)g4f_1234(&buf); break;
            }
            RSCACHE_CHECK_EQ(got, 0);
            RSCACHE_CHECK_EQ(buf.position, 0);
            RSCACHE_CHECK(RSCache_BufferShortRead(&buf));
        }
    }

    /* The smart readers stop at the end instead of peeking the poison byte. */
    {
        int (*readers[])(struct RSCache_Buffer*) = {
            RSCache_BufferGsmart2or4,
            RSCache_BufferGsmart2or4null,
            RSCache_BufferGsmart1or2s,
            RSCache_BufferGsmart1or2,
            RSCache_BufferGsmart1or2extended,
            RSCache_BufferGvarint2,
        };
        for( size_t i = 0; i < sizeof(readers) / sizeof(readers[0]); i++ )
        {
            short_buffer(&buf, backing, sizeof(backing), NULL, 0);
            RSCACHE_CHECK_EQ(readers[i](&buf), 0);
            RSCACHE_CHECK_EQ(buf.position, 0);
            RSCACHE_CHECK(RSCache_BufferShortRead(&buf));
        }
        /* Peek byte present but its second byte is not: the two-byte form
         * fails through G2 and still latches. */
        static const uint8_t wide[] = { 0x80 };
        short_buffer(&buf, backing, sizeof(backing), wide, sizeof(wide));
        RSCACHE_CHECK_EQ(gsmart1or2(&buf), 0);
        RSCACHE_CHECK(RSCache_BufferShortRead(&buf));
        /* A varint2 whose continuation bit runs off the end: 0, the cursor
         * unmoved, like every latching read (it returned the partial 1 and
         * left the cursor past the first group). */
        static const uint8_t cont[] = { 0x81 };
        short_buffer(&buf, backing, sizeof(backing), cont, sizeof(cont));
        RSCACHE_CHECK_EQ(gvarint2(&buf), 0);
        RSCACHE_CHECK_EQ(buf.position, 0);
        RSCACHE_CHECK(RSCache_BufferShortRead(&buf));
    }

    /* Strings: a terminator in range does not latch; a missing one does, and
     * the bytes found are still returned. */
    {
        static const uint8_t ok[] = { 'a', 'b', 0 };
        short_buffer(&buf, backing, sizeof(backing), ok, sizeof(ok));
        char* s = gjstr(&buf);
        RSCACHE_CHECK_STR_EQ(s, "ab");
        free(s);
        RSCACHE_CHECK(!RSCache_BufferShortRead(&buf));

        static const uint8_t cut[] = { 'a', 'b' };
        short_buffer(&buf, backing, sizeof(backing), cut, sizeof(cut));
        s = gjstr(&buf);
        RSCACHE_CHECK_STR_EQ(s, "ab");
        free(s);
        RSCACHE_CHECK(RSCache_BufferShortRead(&buf));

        short_buffer(&buf, backing, sizeof(backing), cut, sizeof(cut));
        s = gstrnl(&buf);
        RSCACHE_CHECK_STR_EQ(s, "ab");
        free(s);
        RSCACHE_CHECK(RSCache_BufferShortRead(&buf));
    }

    /* Sticky: later in-range reads and a manual rewind leave it set; only the
     * explicit clear (or a re-init) resets it. */
    {
        static const uint8_t bytes[] = { 9, 8 };
        short_buffer(&buf, backing, sizeof(backing), bytes, sizeof(bytes));
        RSCACHE_CHECK_EQ(g4_1234(&buf), 0);
        RSCACHE_CHECK(RSCache_BufferShortRead(&buf));
        RSCACHE_CHECK_EQ(g1(&buf), 9);
        RSCACHE_CHECK(RSCache_BufferShortRead(&buf));
        buf.position = 0;
        RSCACHE_CHECK(RSCache_BufferShortRead(&buf));
        RSCache_BufferClearShortRead(&buf);
        RSCACHE_CHECK(!RSCache_BufferShortRead(&buf));
        RSCACHE_CHECK_EQ(g2_12(&buf), 0x0908);
        RSCACHE_CHECK(!RSCache_BufferShortRead(&buf));
        RSCACHE_CHECK_EQ(g1(&buf), 0);
        RSCACHE_CHECK(RSCache_BufferShortRead(&buf));
        RSCache_BufferInit(&buf, backing, sizeof(bytes));
        RSCACHE_CHECK(!RSCache_BufferShortRead(&buf));
    }

    /* Writes never latch, including into an owned buffer that grows. */
    {
        struct RSCache_Buffer owned;
        RSCache_BufferInitAlloc(&owned, 1);
        p4_1234(&owned, 0x01020304);
        p8_12345678(&owned, 5);
        RSCACHE_CHECK(!RSCache_BufferShortRead(&owned));
        RSCache_BufferRelease(&owned);
    }
}

int
main(void)
{
    printf("rsbuffer tests\n");
    test_fixed_width();
    test_float();
    test_usmart();
    test_bigsmart();
    test_shortsmart();
    test_uintsmartshortcompat();
    test_varint2();
    test_strings();
    test_cp1252();
    test_params();
    test_ownership();
    test_mixed_record();
    test_short_read();
    return rscache_test_report("rsbuffer");
}

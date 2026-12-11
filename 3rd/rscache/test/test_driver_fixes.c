/*
 * Direct tests for the shared-code fixes (opstream driver, rsbuffer).
 *
 *   D1  A read that runs past the end latches `short_read` without advancing,
 *       so the old driver kept "reading" zeros until one was taken as the
 *       terminator: a truncated record came back complete. The driver now ends
 *       such a record RSCACHE_OP_END_SHORT_READ (a record with no terminator
 *       RSCACHE_OP_END_EXHAUSTED) and rewinds it, so `_consumed` is 0.
 *       Swept here through every area's public decode on the opstream driver
 *       (seq, bas, obj, npc, loc, spotanim) for every dat2 revision table:
 *       generated records that decode whole, then every proper prefix of each,
 *       none of which may decode whole.
 *   D2  The readers' bound test computed `position + n`, which wraps for a
 *       cursor near UINT32_MAX; now no reader reads, and every one latches.
 *       RSCache_BufferGparams latches a map that runs out part way.
 *   D3  A fixed-width writer handed a value it cannot hold asserted nowhere
 *       and truncated; the writers now assert (a caller bug), and a fits probe
 *       lets each encoder refuse such a record first. Tested here through the
 *       probe and through an encoder, never by letting an assert fire.
 */
#define _POSIX_C_SOURCE 200809L /* dup, dup2, fileno */

#include "rscache_test.h"

#include "datatypes/dat2_config_bas.h"
#include "datatypes/dat2_config_loc.h"
#include "datatypes/dat2_config_npc.h"
#include "datatypes/dat2_config_obj.h"
#include "datatypes/dat2_config_sequence.h"
#include "datatypes/dat2_config_spotanim.h"
#include "forms/parts/opstream.h"
#include "forms/seq/seq_forms.h"
#include "rsbuffer.h"
#include "rscache.h"
#include "rscache_alloc.h"
#include "rscache_presence.h"
#include "rscache_profile.h"
#include "revisions/revisions.h"

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint32_t g_rng = 0x2545F491u;

static uint32_t
rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

/* ---- D1: the prefix sweep ---------------------------------------------------- */

/* One area: its form for a revision table, and "does this decode whole?"
 * through the public entry point. */
struct Area
{
    const char* name;
    const struct RSCache_OpForm* (*form)(const struct RSCache_Rev* rev);
    /* -1: the decode rejected the bytes; else bytes consumed. */
    int (*decode)(const struct RSCache* profile, const uint8_t* data, int size);
};

static const struct RSCache_OpForm*
form_seq(const struct RSCache_Rev* rev)
{
    return rev->seq.seq;
}
static const struct RSCache_OpForm*
form_bas(const struct RSCache_Rev* rev)
{
    return rev->seq.bas;
}
static const struct RSCache_OpForm*
form_obj(const struct RSCache_Rev* rev)
{
    return rev->obj.obj;
}
static const struct RSCache_OpForm*
form_npc(const struct RSCache_Rev* rev)
{
    return rev->npc.npc;
}
static const struct RSCache_OpForm*
form_loc(const struct RSCache_Rev* rev)
{
    return rev->loc.loc;
}
static const struct RSCache_OpForm*
form_spotanim(const struct RSCache_Rev* rev)
{
    return rev->misc.spotanim;
}

/* The decoders take a writable pointer; they never write through it. */
static char*
mut(const uint8_t* data)
{
    return (char*)(uintptr_t)data;
}

static int
decode_seq(const struct RSCache* p, const uint8_t* d, int n)
{
    struct RSCache_Dat2ConfigSequence* r = RSCache_Dat2ConfigSequenceNewDecodeProfile(p, mut(d), n);
    if( !r )
        return -1;
    int c = r->_consumed;
    RSCache_Dat2ConfigSequenceFree(r);
    return c;
}
static int
decode_bas(const struct RSCache* p, const uint8_t* d, int n)
{
    struct RSCache_Dat2ConfigBas* r = RSCache_Dat2ConfigBasNewDecodeProfile(p, mut(d), n);
    if( !r )
        return -1;
    int c = r->_consumed;
    RSCache_Dat2ConfigBasFree(r);
    return c;
}
static int
decode_obj(const struct RSCache* p, const uint8_t* d, int n)
{
    struct RSCache_Dat2ConfigObj* r = RSCache_Dat2ConfigObjNewDecodeProfile(p, mut(d), n);
    if( !r )
        return -1;
    int c = r->_consumed;
    RSCache_Dat2ConfigObjFree(r);
    return c;
}
static int
decode_npc(const struct RSCache* p, const uint8_t* d, int n)
{
    struct RSCache_Dat2ConfigNpc* r = RSCache_Dat2ConfigNpcNewDecodeProfile(p, mut(d), n);
    if( !r )
        return -1;
    int c = r->_consumed;
    RSCache_Dat2ConfigNpcFree(r);
    return c;
}
static int
decode_loc(const struct RSCache* p, const uint8_t* d, int n)
{
    struct RSCache_Dat2ConfigLoc* r = RSCache_Dat2ConfigLocNewDecodeProfile(p, mut(d), n);
    if( !r )
        return -1;
    int c = r->_consumed;
    RSCache_Dat2ConfigLocFree(r);
    return c;
}
static int
decode_spotanim(const struct RSCache* p, const uint8_t* d, int n)
{
    struct RSCache_Dat2ConfigSpotanim* r = RSCache_Dat2ConfigSpotanimNewDecodeProfile(p, mut(d), n);
    if( !r )
        return -1;
    int c = r->_consumed;
    RSCache_Dat2ConfigSpotanimFree(r);
    return c;
}

static const struct Area k_areas[] = {
    { "seq", form_seq, decode_seq },       { "bas", form_bas, decode_bas },
    { "obj", form_obj, decode_obj },       { "npc", form_npc, decode_npc },
    { "loc", form_loc, decode_loc },       { "spotanim", form_spotanim, decode_spotanim },
};
#define AREA_COUNT ((int)(sizeof(k_areas) / sizeof(k_areas[0])))

/* Every dat2 revision table the sweep runs, by profile name. */
static const char* const k_profiles[] = {
    "osrs184", "osrs230", "osrs236", "osrs237", "osrs239", "osrs243", "rs530", "rs643", "rs727",
};
#define PROFILE_COUNT ((int)(sizeof(k_profiles) / sizeof(k_profiles[0])))

/* Records to find per (area, profile), and how hard to look. */
#define SWEEP_RECORDS 40
#define SWEEP_TRIES 400000
#define SWEEP_BYTES 48

/* Silence the decoders' "unknown opcode" lines: the generator makes many. */
static int g_saved_stdout = -1;
static int g_saved_stderr = -1;

static void
quiet_begin(void)
{
    fflush(stdout);
    fflush(stderr);
    if( g_saved_stdout < 0 )
    {
        g_saved_stdout = dup(1);
        g_saved_stderr = dup(2);
    }
    FILE* null = fopen("/dev/null", "w");
    assert(null);
    dup2(fileno(null), 1);
    dup2(fileno(null), 2);
    fclose(null);
}

static void
quiet_end(void)
{
    fflush(stdout);
    fflush(stderr);
    dup2(g_saved_stdout, 1);
    dup2(g_saved_stderr, 2);
}

/*
 * A candidate: bytes whose every other byte or so is one of the form's codes
 * (the rest random), decoded through the public entry point. Where the decode
 * stopped is a record when decoding exactly that many bytes consumes them all.
 */
static int
sweep_one(
    const struct Area* area,
    const struct RSCache* profile,
    const struct RSCache_OpForm* form,
    int* prefixes_out,
    int* whole_prefixes_out)
{
    uint8_t buf[SWEEP_BYTES];
    int found = 0;
    for( int t = 0; t < SWEEP_TRIES && found < SWEEP_RECORDS; t++ )
    {
        for( int i = 0; i < SWEEP_BYTES; i++ )
            buf[i] = (rnd() % 3) ? form->rows[rnd() % form->row_count].code : (uint8_t)rnd();
        /* Keep the terminator rare early on, so records have opcodes. */
        int c = area->decode(profile, buf, SWEEP_BYTES);
        if( c < 2 || c >= SWEEP_BYTES )
            continue;
        if( area->decode(profile, buf, c) != c )
            continue;
        found++;
        for( int p = 1; p < c; p++ )
        {
            (*prefixes_out)++;
            if( area->decode(profile, buf, p) == p )
            {
                (*whole_prefixes_out)++;
                if( *whole_prefixes_out <= 3 )
                {
                    quiet_end();
                    printf(
                        "   %s %s: a %d-byte prefix of a %d-byte record decodes whole:",
                        area->name,
                        profile->rev->name,
                        p,
                        c);
                    for( int k = 0; k < c; k++ )
                        printf(" %02x", buf[k]);
                    printf("\n");
                    quiet_begin();
                }
            }
        }
    }
    return found;
}

static void
test_d1_prefix_sweep(void)
{
    RSCACHE_TEST_GROUP("D1: no proper prefix of a record decodes whole (every area, every table)");
    for( int a = 0; a < AREA_COUNT; a++ )
    {
        int records = 0;
        int prefixes = 0;
        int whole = 0;
        int tables = 0;
        for( int p = 0; p < PROFILE_COUNT; p++ )
        {
            struct RSCache profile;
            RSCACHE_CHECK(RSCache_ProfileByName(k_profiles[p], &profile));
            if( !profile.rev )
                continue;
            const struct RSCache_OpForm* form = k_areas[a].form(profile.rev);
            if( !form )
                continue;
            tables++;
            quiet_begin();
            int found = sweep_one(&k_areas[a], &profile, form, &prefixes, &whole);
            quiet_end();
            records += found;
            /* The generator must reach every table: a sweep of nothing passes. */
            if( found < SWEEP_RECORDS )
                printf(
                    "   %s %s: only %d records generated\n",
                    k_areas[a].name,
                    profile.rev->name,
                    found);
            RSCACHE_CHECK(found >= SWEEP_RECORDS / 2);
        }
        printf(
            "   %-8s %d tables, %d records, %d prefixes, %d decoded whole\n",
            k_areas[a].name,
            tables,
            records,
            prefixes,
            whole);
        RSCACHE_CHECK(tables > 0);
        RSCACHE_CHECK(prefixes > 0);
        RSCACHE_CHECK_EQ(whole, 0);
    }
}

/* The driver itself: a code whose payload runs out, and a stream with no
 * terminator, end without consuming anything. */
static void
test_d1_driver(void)
{
    RSCACHE_TEST_GROUP("D1: the driver ends a truncated record SHORT_READ / EXHAUSTED, rewound");
    struct RSCache_Dat2ConfigSequence rec;

    /* seq_osrs_v3 opcode 2 is a u16 (frame step); one byte of it. */
    uint8_t short_payload[] = { 2, 0x01 };
    struct RSCache_Buffer b;
    memset(&rec, 0, sizeof(rec));
    RSCache_BufferInit(&b, short_payload, sizeof(short_payload));
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(&seq_osrs_v3, &rec, &b);
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_SHORT_READ);
    RSCACHE_CHECK_EQ(b.position, 0u);
    RSCache_Dat2ConfigSequenceFreeInplace(&rec);

    /* A whole opcode and no terminator. */
    uint8_t no_end[] = { 2, 0x00, 0x05 };
    memset(&rec, 0, sizeof(rec));
    RSCache_BufferInit(&b, no_end, sizeof(no_end));
    end = RSCache_OpStreamDecode(&seq_osrs_v3, &rec, &b);
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_EXHAUSTED);
    RSCACHE_CHECK_EQ(b.position, 0u);
    RSCache_Dat2ConfigSequenceFreeInplace(&rec);

    /* The same with its terminator is a record. */
    uint8_t whole[] = { 2, 0x00, 0x05, 0 };
    memset(&rec, 0, sizeof(rec));
    RSCache_BufferInit(&b, whole, sizeof(whole));
    end = RSCache_OpStreamDecode(&seq_osrs_v3, &rec, &b);
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_TERMINATOR);
    RSCACHE_CHECK_EQ(b.position, 4u);
    RSCache_Dat2ConfigSequenceFreeInplace(&rec);
}

/* ---- D2 ---------------------------------------------------------------------- */

static void
test_d2_bounds(void)
{
    RSCACHE_TEST_GROUP("D2: no reader reads at a cursor near UINT32_MAX; each latches");
    /* `data` is a valid 8-byte array: an over-read would index ~4 GiB past it
     * and fault (ASan reports it), which the old `position + n` test allowed. */
    uint8_t bytes[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const uint32_t positions[] = {
        UINT32_MAX, UINT32_MAX - 1, UINT32_MAX - 2, UINT32_MAX - 3, UINT32_MAX - 7,
        (uint32_t)INT_MAX, (uint32_t)INT_MAX + 1u, 9, 8,
    };
    for( size_t i = 0; i < sizeof(positions) / sizeof(positions[0]); i++ )
    {
        struct RSCache_Buffer b;
#define READ_LATCHES(expr)                                                                         \
    do                                                                                             \
    {                                                                                              \
        RSCache_BufferInit(&b, bytes, sizeof(bytes));                                              \
        b.position = positions[i];                                                                 \
        (void)(expr);                                                                              \
        RSCACHE_CHECK(b.short_read);                                                               \
        RSCACHE_CHECK_EQ(b.position, positions[i]);                                                \
    } while( 0 )
        READ_LATCHES(g1(&b));
        READ_LATCHES(g1s(&b));
        READ_LATCHES(g2_12(&b));
        READ_LATCHES(g2s_12(&b));
        READ_LATCHES(g3_123(&b));
        READ_LATCHES(g4_1234(&b));
        READ_LATCHES(RSCache_BufferG8_12345678(&b));
        READ_LATCHES(gsmart1or2(&b));
        READ_LATCHES(gsmart1or2s(&b));
        READ_LATCHES(gsmart2or4(&b));
        READ_LATCHES(gsmart2or4null(&b));
#undef READ_LATCHES
    }
    /* Exactly at the end, a 1-byte read latches; one before it does not. */
    struct RSCache_Buffer b;
    RSCache_BufferInit(&b, bytes, sizeof(bytes));
    b.position = 7;
    RSCACHE_CHECK_EQ(g1(&b), 8);
    RSCACHE_CHECK(!b.short_read);
    RSCACHE_CHECK_EQ(g1(&b), 0);
    RSCACHE_CHECK(b.short_read);
}

static void
params_free(struct RSCache_Params* params)
{
    for( int j = 0; j < params->count; j++ )
        RSCACHE_FREE(params->values[j]);
    RSCACHE_FREE(params->keys);
    RSCACHE_FREE(params->values);
    RSCACHE_FREE(params->kinds);
}

static void
test_d2_gparams(void)
{
    RSCACHE_TEST_GROUP("D2: a params map that runs out part way latches");
    /* count 2: one whole int param (kind 0, key 1, value 7), then a second cut
     * off inside its key. */
    uint8_t cut[] = { 2, 0, 0, 0, 1, 0, 0, 0, 7, 0, 0 };
    struct RSCache_Buffer b;
    RSCache_BufferInit(&b, cut, sizeof(cut));
    struct RSCache_Params params;
    memset(&params, 0, sizeof(params));
    RSCache_BufferGparams(&b, &params, RSCACHE_PARAM_KEY_U24);
    RSCACHE_CHECK(b.short_read);
    RSCACHE_CHECK_EQ(params.count, 0);
    params_free(&params);

    /* The whole map does not latch. */
    uint8_t whole[] = { 1, 0, 0, 0, 1, 0, 0, 0, 7 };
    RSCache_BufferInit(&b, whole, sizeof(whole));
    memset(&params, 0, sizeof(params));
    RSCache_BufferGparams(&b, &params, RSCACHE_PARAM_KEY_U24);
    RSCACHE_CHECK(!b.short_read);
    RSCACHE_CHECK_EQ(params.count, 1);
    RSCACHE_CHECK_EQ(b.position, (uint32_t)sizeof(whole));
    params_free(&params);
}

/* ---- D3 ---------------------------------------------------------------------- */

static void
test_d3_writer_ranges(void)
{
    RSCACHE_TEST_GROUP("D3: each writer's range, signed and unsigned (probe)");
    struct
    {
        const char* name;
        void (*put)(struct RSCache_Buffer*, int);
        long long lo;
        long long hi;
    } writers[] = {
        { "p1", RSCache_BufferP1, 0, 0xFF },
        { "p1s", RSCache_BufferP1s, -128, 127 },
        { "p2_12", RSCache_BufferP2_12, 0, 0xFFFF },
        { "p2s_12", RSCache_BufferP2s_12, -32768, 32767 },
        { "p3_123", RSCache_BufferP3_123, 0, 0xFFFFFF },
        { "psmart1or2", RSCache_BufferPsmart1or2, 0, 32767 },
        { "psmart1or2s", RSCache_BufferPsmart1or2s, -16384, 16383 },
        { "psmart2or4", RSCache_BufferPsmart2or4, 0, INT_MAX },
        { "psmart2or4null", RSCache_BufferPsmart2or4null, -1, INT_MAX },
    };
    for( size_t i = 0; i < sizeof(writers) / sizeof(writers[0]); i++ )
    {
        const long long probes[] = { writers[i].lo, writers[i].hi, writers[i].lo - 1, writers[i].hi + 1 };
        for( int k = 0; k < 4; k++ )
        {
            long long v = probes[k];
            if( v < INT_MIN || v > INT_MAX )
                continue;
            struct RSCache_Buffer probe;
            RSCache_BufferInitProbe(&probe);
            writers[i].put(&probe, (int)v);
            bool fits = v >= writers[i].lo && v <= writers[i].hi;
            if( RSCache_BufferUnfit(&probe) == fits )
                printf("   %s(%lld): unfit %d\n", writers[i].name, v, RSCache_BufferUnfit(&probe));
            RSCACHE_CHECK(RSCache_BufferUnfit(&probe) != fits);
            RSCache_BufferRelease(&probe);
        }
    }
}

static void
test_d3_encode_refuses(void)
{
    RSCACHE_TEST_GROUP("D3: an encoder refuses a value its layout cannot hold, writing nothing");
    struct RSCache_Dat2ConfigSpotanim s;
    RSCache_Dat2ConfigSpotanimInit(&s);
    s.resizeh = 70000; /* opcode 4 is a u16 */
    RSCache_PresenceSet(&s.present, RSCACHE_SPOTANIM_FIELD_RESIZEH);
    uint8_t out[1024];
    memset(out, 0xAA, sizeof(out));
    uint32_t bound = RSCache_Dat2ConfigSpotanimEncodeBound(&s);
    assert(bound <= sizeof(out));
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigSpotanimEncode(&s, out, bound), 0u);
    RSCACHE_CHECK_EQ(out[0], 0xAA);
    /* In range, it writes. */
    s.resizeh = 65535;
    RSCACHE_CHECK(RSCache_Dat2ConfigSpotanimEncode(&s, out, bound) > 0u);
    RSCache_Dat2ConfigSpotanimFreeInplace(&s);
}

int
main(void)
{
    test_d1_driver();
    test_d1_prefix_sweep();
    test_d2_bounds();
    test_d2_gparams();
    test_d3_writer_ranges();
    test_d3_encode_refuses();

    if( rscache_test_failures )
    {
        printf("driver-fixes: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("driver-fixes: %d checks passed\n", rscache_test_checks);
    return 0;
}

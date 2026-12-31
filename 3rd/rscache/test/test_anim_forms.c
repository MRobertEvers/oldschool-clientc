/*
 * Differential test: the anim forms (src/forms/anim/) against the pre-forms
 * frame and framemap codecs they replaced.
 *
 * THE ORACLE. The test/anim_oracle/ .inc files are src/datatypes/dat2_frame.c and
 * dat2_framemap.c as they stood at 290fbfdb, before the migration (regen.sh).
 * They are #included below with every public symbol renamed RSCache_* ->
 * Old_*, so one binary holds both codecs and compares them on the same bytes.
 *
 *     make -C 3rd/rscache BUILD=build build/test_anim_forms
 *     (cd 3rd/rscache && ./build/test_anim_forms)
 *
 * Under the sanitizers, in a build dir of its own (CFLAGS on the command line
 * replaces the makefile's, so pass the full set):
 *
 *     make -C 3rd/rscache BUILD=build_anim_asan \
 *         CFLAGS="-std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined" \
 *         LDLIBS="-lm -fsanitize=address,undefined" build_anim_asan/test_anim_forms
 *
 * Parts:
 *   (a) slots: every revision table's frame / framemap form is the one the
 *       oracle's CodecVersion picks for that revision's profile (fed the codec
 *       pins the profile functions used to set);
 *   (b) framemaps: seeded random records in each layout, decoded by every form
 *       old and new, re-encoded every way; truncated, corrupted and random
 *       bytes likewise;
 *   (c) frames: seeded random frames against random framemaps, both layouts;
 *       truncated, corrupted and random bytes. The pre-forms frame decoder
 *       asserts on data (a framemap id that is not its framemap's, a flag count
 *       above the framemap length), so every frame decode runs in a forked
 *       child on both sides and the exit status is compared too.
 *
 * No asset in the corpus cache (cache254.lostcity, dat1) is a dat2 frame or
 * framemap: dat1 animation is dat1_anim_frame.c, which this migration did not
 * touch. The corpus cannot exercise this code.
 */

#define _GNU_SOURCE
#include "rscache.h"
#include "rscache_revs.h"
#include "rscache_alloc.h"
#include "rsbuffer.h"
#include "dat2disk.h"
#include "filelist.h"
#include "reference_table.h"
#include "datatypes/dat2_animaya.h"
#include "datatypes/dat2_skeletalbase.h"
#include "rscache_test.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

/* ================================================ the oracle, renamed === */

/* Constants the migration deleted from the headers. */
#ifndef RSCACHE_CODEC_FRAME_V1
#define RSCACHE_CODEC_FRAME_V1 1
#define RSCACHE_CODEC_FRAME_V2 2
#endif
#ifndef RSCACHE_CODEC_FRAMEMAP_V1
#define RSCACHE_CODEC_FRAMEMAP_V1 1
#define RSCACHE_CODEC_FRAMEMAP_V2 2
#define RSCACHE_CODEC_FRAMEMAP_V3 3
#endif

#define RSCache_Dat2FrameCodecVersion Old_Dat2FrameCodecVersion
#define RSCache_Dat2FrameNewDecodeCodec Old_Dat2FrameNewDecodeCodec
#define RSCache_Dat2FrameNewDecodeProfile Old_Dat2FrameNewDecodeProfile
#define RSCache_Dat2FrameNewDecode2 Old_Dat2FrameNewDecode2
#define RSCache_Dat2FrameEncodeBoundCodec Old_Dat2FrameEncodeBoundCodec
#define RSCache_Dat2FrameEncodeBound Old_Dat2FrameEncodeBound
#define RSCache_Dat2FrameEncodeCodec Old_Dat2FrameEncodeCodec
#define RSCache_Dat2FrameEncode Old_Dat2FrameEncode
#define RSCache_Dat2FrameFramemapIdFromFileCodec Old_Dat2FrameFramemapIdFromFileCodec
#define RSCache_Dat2FrameFramemapIdFromFileProfile Old_Dat2FrameFramemapIdFromFileProfile
#define RSCache_Dat2FrameFramemapIdFromFile Old_Dat2FrameFramemapIdFromFile
#define RSCache_Dat2FrameFree Old_Dat2FrameFree
#define RSCache_Dat2FramemapCodecVersion Old_Dat2FramemapCodecVersion
#define RSCache_Dat2FramemapNewFromArchive Old_Dat2FramemapNewFromArchive
#define RSCache_Dat2FramemapNewFromArchiveProfile Old_Dat2FramemapNewFromArchiveProfile
#define RSCache_Dat2FramemapIdFromFrameArchive Old_Dat2FramemapIdFromFrameArchive
#define RSCache_Dat2FramemapNewDecodeCodec Old_Dat2FramemapNewDecodeCodec
#define RSCache_Dat2FramemapNewDecodeProfile Old_Dat2FramemapNewDecodeProfile
#define RSCache_Dat2FramemapNewDecode2 Old_Dat2FramemapNewDecode2
#define RSCache_Dat2FramemapEncodeBound Old_Dat2FramemapEncodeBound
#define RSCache_Dat2FramemapEncodeBoundCodec Old_Dat2FramemapEncodeBoundCodec
#define RSCache_Dat2FramemapEncode Old_Dat2FramemapEncode
#define RSCache_Dat2FramemapEncodeCodec Old_Dat2FramemapEncodeCodec
#define RSCache_Dat2FramemapFree Old_Dat2FramemapFree

#include "oracle_enter.h"

int Old_Dat2FrameCodecVersion(const struct RSCache* cache);
struct RSCache_Dat2Frame* Old_Dat2FrameNewDecodeCodec(
    int, struct RSCache_Dat2Framemap*, char*, int, int);
struct RSCache_Dat2Frame* Old_Dat2FrameNewDecodeProfile(
    const struct RSCache*, int, struct RSCache_Dat2Framemap*, char*, int);
struct RSCache_Dat2Frame* Old_Dat2FrameNewDecode2(int, struct RSCache_Dat2Framemap*, char*, int);
uint32_t Old_Dat2FrameEncodeBoundCodec(const struct RSCache_Dat2Frame*, int);
uint32_t Old_Dat2FrameEncodeBound(const struct RSCache_Dat2Frame*);
uint32_t Old_Dat2FrameEncodeCodec(
    const struct RSCache_Dat2Frame*, int, const struct RSCache_Dat2Framemap*, uint8_t*, uint32_t);
uint32_t Old_Dat2FrameEncode(const struct RSCache_Dat2Frame*, uint8_t*, uint32_t);
int Old_Dat2FrameFramemapIdFromFileCodec(char*, int, int);
int Old_Dat2FrameFramemapIdFromFileProfile(const struct RSCache*, char*, int);
int Old_Dat2FrameFramemapIdFromFile(char*, int);
void Old_Dat2FrameFree(struct RSCache_Dat2Frame*);
int Old_Dat2FramemapCodecVersion(const struct RSCache* cache);
struct RSCache_Dat2Framemap* Old_Dat2FramemapNewFromArchive(struct RSCache_Dat2DiskArchive*, int);
struct RSCache_Dat2Framemap* Old_Dat2FramemapNewFromArchiveProfile(
    const struct RSCache*, struct RSCache_Dat2DiskArchive*, int);
int Old_Dat2FramemapIdFromFrameArchive(char*, int);
struct RSCache_Dat2Framemap* Old_Dat2FramemapNewDecodeCodec(int, char*, int, int);
struct RSCache_Dat2Framemap* Old_Dat2FramemapNewDecodeProfile(const struct RSCache*, int, char*, int);
struct RSCache_Dat2Framemap* Old_Dat2FramemapNewDecode2(int, char*, int);
uint32_t Old_Dat2FramemapEncodeBound(const struct RSCache_Dat2Framemap*);
uint32_t Old_Dat2FramemapEncodeBoundCodec(const struct RSCache_Dat2Framemap*, int);
uint32_t Old_Dat2FramemapEncode(const struct RSCache_Dat2Framemap*, uint8_t*, uint32_t);
uint32_t Old_Dat2FramemapEncodeCodec(const struct RSCache_Dat2Framemap*, int, uint8_t*, uint32_t);
void Old_Dat2FramemapFree(struct RSCache_Dat2Framemap*);

#include "oracle_writers.h" /* EXEMPTION (D3): the old writers */
#include "anim_oracle/dat2_frame_old.inc"
#include "anim_oracle/dat2_framemap_old.inc"

#include "oracle_leave.h"

#undef RSCache_Dat2FrameCodecVersion
#undef RSCache_Dat2FrameNewDecodeCodec
#undef RSCache_Dat2FrameNewDecodeProfile
#undef RSCache_Dat2FrameNewDecode2
#undef RSCache_Dat2FrameEncodeBoundCodec
#undef RSCache_Dat2FrameEncodeBound
#undef RSCache_Dat2FrameEncodeCodec
#undef RSCache_Dat2FrameEncode
#undef RSCache_Dat2FrameFramemapIdFromFileCodec
#undef RSCache_Dat2FrameFramemapIdFromFileProfile
#undef RSCache_Dat2FrameFramemapIdFromFile
#undef RSCache_Dat2FrameFree
#undef RSCache_Dat2FramemapCodecVersion
#undef RSCache_Dat2FramemapNewFromArchive
#undef RSCache_Dat2FramemapNewFromArchiveProfile
#undef RSCache_Dat2FramemapIdFromFrameArchive
#undef RSCache_Dat2FramemapNewDecodeCodec
#undef RSCache_Dat2FramemapNewDecodeProfile
#undef RSCache_Dat2FramemapNewDecode2
#undef RSCache_Dat2FramemapEncodeBound
#undef RSCache_Dat2FramemapEncodeBoundCodec
#undef RSCache_Dat2FramemapEncode
#undef RSCache_Dat2FramemapEncodeCodec
#undef RSCache_Dat2FramemapFree

/*
 * The FRAME / FRAMEMAP codec pins the RS2 dat2 profile functions set before
 * the revision tables replaced them (src/revisions/rev_dat2_rs*.c at
 * 290fbfdb). The oracle's CodecVersion reads them; a profile made today has
 * none, so they are given back here.
 */
static struct RSCacheOracle
anim_oracle_pins(struct RSCache real)
{
    struct RSCacheOracle p = oracle_profile(&real);
    if( p.game != RSCACHE_GAME_RS2 || p.epoch != RSCACHE_EPOCH_DAT2 )
        return p;
    if( p.revision == 530 || p.revision == 558 )
        p.codec[ORACLE_TYPE_FRAMEMAP] = RSCACHE_CODEC_FRAMEMAP_V3;
    if( p.revision == 634 || p.revision == 643 || p.revision == 727 )
    {
        p.codec[ORACLE_TYPE_FRAME] = RSCACHE_CODEC_FRAME_V2;
        p.codec[ORACLE_TYPE_FRAMEMAP] = RSCACHE_CODEC_FRAMEMAP_V3;
    }
    return p;
}

static struct RSCache
profile_for(const struct RSCache_Rev* t)
{
    return RSCache_ProfileForIdentity(t->game, t->epoch, t->revision, t->quirks);
}

/* ============================================= (a) what each revision gets === */

/*
 * Pinned BEFORE the migration: the frame and framemap codec the pre-forms
 * derivation (incl. profile pins) gives each revision table's identity.
 */
struct anim_pin
{
    const char* name;
    int frame;
    int framemap;
};

static const struct anim_pin ANIM_PINS[] = {
    { "lc225", 1, 1 },          { "lc245_2", 1, 1 },        { "lc254", 1, 1 },
    { "lc289", 1, 1 },          { "rs377", 1, 1 },          { "osrs184", 1, 1 },
    { "osrs184_kronos", 1, 1 }, { "osrs222", 1, 1 }, { "osrs223", 1, 1 }, { "osrs224", 1, 1 }, { "osrs225", 1, 1 }, { "osrs226", 1, 1 }, { "osrs227", 1, 1 }, { "osrs228", 1, 1 }, { "osrs229", 1, 1 }, { "osrs230", 1, 1 },        { "osrs231", 1, 1 },
    { "osrs232", 1, 1 },        { "osrs233", 1, 1 },        { "osrs234", 1, 1 },
    { "osrs235", 1, 1 },        { "osrs236", 1, 1 },        { "osrs237", 1, 1 },
    { "osrs238", 1, 1 },        { "osrs239", 1, 1 }, { "osrs240", 1, 1 },        { "osrs241", 1, 1 },
    { "osrs242", 1, 1 },        { "osrs243", 1, 1 },        { "rs530", 1, 3 },
    { "rs558", 1, 3 },          { "rs634", 2, 3 },          { "rs634_void", 2, 3 },
    { "rs643", 2, 3 },          { "rs643_void", 2, 3 },     { "rs727", 2, 3 },
    { "osrs1", 1, 1 },
};
#define ANIM_PIN_COUNT ((int)(sizeof(ANIM_PINS) / sizeof(ANIM_PINS[0])))

static const struct anim_pin*
anim_pin_for(const char* name)
{
    for( int i = 0; i < ANIM_PIN_COUNT; i++ )
        if( strcmp(ANIM_PINS[i].name, name) == 0 )
            return &ANIM_PINS[i];
    return NULL;
}

static void
test_pins(void)
{
    RSCACHE_TEST_GROUP("(a) oracle derivation per revision table");

    RSCACHE_CHECK_EQ(ANIM_PIN_COUNT, rscache_revs_count);
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        const struct RSCache_Rev* t = rscache_revs[i];
        const struct anim_pin* pin = anim_pin_for(t->name);
        RSCACHE_CHECK(pin != NULL);
        if( !pin )
            continue;
        struct RSCacheOracle old = anim_oracle_pins(profile_for(t));
        RSCACHE_CHECK_EQ(Old_Dat2FrameCodecVersion(&old), pin->frame);
        RSCACHE_CHECK_EQ(Old_Dat2FramemapCodecVersion(&old), pin->framemap);
    }
}

/* ============================================================ helpers === */

static uint32_t g_rng = 0x5eed1234u;

static uint32_t
rng(void)
{
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static int
rng_range(int lo, int hi_inclusive)
{
    return lo + (int)(rng() % (uint32_t)(hi_inclusive - lo + 1));
}

static const struct RSCache_FrameForm* const FRAME_FORMS[] = { &RSCACHE_FRAME_V1,
                                                               &RSCACHE_FRAME_V2 };
static const int FRAME_CODECS[] = { RSCACHE_CODEC_FRAME_V1, RSCACHE_CODEC_FRAME_V2 };
#define FRAME_FORM_COUNT 2

static const struct RSCache_FramemapForm* const FRAMEMAP_FORMS[] = {
    &RSCACHE_FRAMEMAP_V1, &RSCACHE_FRAMEMAP_V2, &RSCACHE_FRAMEMAP_V3
};
static const int FRAMEMAP_CODECS[] = { RSCACHE_CODEC_FRAMEMAP_V1,
                                       RSCACHE_CODEC_FRAMEMAP_V2,
                                       RSCACHE_CODEC_FRAMEMAP_V3 };
#define FRAMEMAP_FORM_COUNT 3

/* Bytes the new code reads live in an exact-size allocation, so a sanitizer
 * sees any read past them. The oracle's copy carries slack: the pre-forms
 * frame decoder copies its flag stream without a bound (a known old bug), and
 * the test is about what both decode, not about that overread. */
#define ORACLE_SLACK 512

struct bytes
{
    uint8_t* exact;
    uint8_t* slack;
    int size;
};

static struct bytes
bytes_make(const uint8_t* src, int size)
{
    struct bytes b;
    b.size = size;
    b.exact = malloc((size_t)(size > 0 ? size : 1));
    b.slack = calloc((size_t)size + ORACLE_SLACK, 1);
    assert(b.exact);
    assert(b.slack);
    if( size > 0 )
    {
        memcpy(b.exact, src, (size_t)size);
        memcpy(b.slack, src, (size_t)size);
    }
    return b;
}

static void
bytes_free(struct bytes* b)
{
    free(b->exact);
    free(b->slack);
}

/* ======================================================== comparators === */

static bool
framemap_eq(const struct RSCache_Dat2Framemap* a, const struct RSCache_Dat2Framemap* b)
{
    if( !a || !b )
        return a == b;
    if( a->id != b->id || a->length != b->length )
        return false;
    if( a->has_transform_actor != b->has_transform_actor || a->has_masks != b->has_masks )
        return false;
    if( a->tail_size != b->tail_size )
        return false;
    for( int i = 0; i < a->length; i++ )
    {
        if( a->types[i] != b->types[i] )
            return false;
        if( a->bone_groups_lengths[i] != b->bone_groups_lengths[i] )
            return false;
        for( int j = 0; j < a->bone_groups_lengths[i]; j++ )
            if( a->bone_groups[i][j] != b->bone_groups[i][j] )
                return false;
        if( a->has_transform_actor && a->transform_actor[i] != b->transform_actor[i] )
            return false;
        if( a->has_masks && a->masks[i] != b->masks[i] )
            return false;
    }
    if( (a->transform_actor == NULL) != (b->transform_actor == NULL) )
        return false;
    if( (a->masks == NULL) != (b->masks == NULL) )
        return false;
    if( (a->tail == NULL) != (b->tail == NULL) )
        return false;
    if( a->tail_size > 0 && memcmp(a->tail, b->tail, (size_t)a->tail_size) != 0 )
        return false;
    return true;
}

static bool
frame_eq(const struct RSCache_Dat2Frame* a, const struct RSCache_Dat2Frame* b)
{
    if( !a || !b )
        return a == b;
    if( a->_id != b->_id || a->_framemap != b->_framemap || a->framemap_id != b->framemap_id )
        return false;
    if( a->translator_count != b->translator_count || a->showing != b->showing )
        return false;
    if( a->flag_count != b->flag_count )
        return false;
    if( a->flag_count > 0 && memcmp(a->bone_flags, b->bone_flags, (size_t)a->flag_count) != 0 )
        return false;
    for( int i = 0; i < a->translator_count; i++ )
    {
        if( a->index_frame_ids[i] != b->index_frame_ids[i] ||
            a->translator_arg_x[i] != b->translator_arg_x[i] ||
            a->translator_arg_y[i] != b->translator_arg_y[i] ||
            a->translator_arg_z[i] != b->translator_arg_z[i] ||
            a->synthesized[i] != b->synthesized[i] )
            return false;
    }
    return true;
}

/* ========================================================= generators === */

static void
put1(uint8_t* buf, int* n, int cap, int v)
{
    if( *n < cap )
        buf[*n] = (uint8_t)v;
    (*n)++;
}

/* A framemap in form `k` (0: v1, 1: v2, 2: v3). */
static int
gen_framemap(uint8_t* buf, int cap, int k)
{
    int n = 0;
    int count = rng_range(0, 40);
    int lens[64];
    put1(buf, &n, cap, count);
    for( int i = 0; i < count; i++ )
        put1(buf, &n, cap, rng() % 8 == 0 ? (int)(rng() & 0xFF) : rng_range(0, 10));
    if( k >= 1 )
        for( int i = 0; i < count; i++ )
            put1(buf, &n, cap, (int)(rng() & 0xFF));
    if( k >= 2 )
        for( int i = 0; i < count; i++ )
        {
            int m = (int)(rng() & 0xFFFF);
            put1(buf, &n, cap, m >> 8);
            put1(buf, &n, cap, m);
        }
    for( int i = 0; i < count; i++ )
    {
        lens[i] = rng_range(0, 8);
        put1(buf, &n, cap, lens[i]);
    }
    for( int i = 0; i < count; i++ )
        for( int j = 0; j < lens[i]; j++ )
            put1(buf, &n, cap, (int)(rng() & 0xFF));
    if( rng() % 3 == 0 )
    {
        int tail = rng_range(1, 6);
        for( int i = 0; i < tail; i++ )
            put1(buf, &n, cap, (int)(rng() & 0xFF));
    }
    assert(n <= cap);
    return n;
}

static void
put_smart1or2s(uint8_t* buf, int* n, int cap, int v)
{
    if( v >= -64 && v < 64 )
        put1(buf, n, cap, v + 64);
    else
    {
        int u = v + 49152;
        put1(buf, n, cap, u >> 8);
        put1(buf, n, cap, u);
    }
}

/* A frame in form `fi` (0: v1, 1: v2) against `fm`. */
static int
gen_frame(uint8_t* buf, int cap, int fi, const struct RSCache_Dat2Framemap* fm)
{
    int n = 0;
    uint8_t flags[256];
    if( fi == 1 )
        put1(buf, &n, cap, (int)(rng() & 0xFF));
    put1(buf, &n, cap, fm->id >> 8);
    put1(buf, &n, cap, fm->id);
    int count = fm->length > 0 ? rng_range(0, fm->length) : 0;
    put1(buf, &n, cap, count);
    for( int i = 0; i < count; i++ )
    {
        int r = (int)(rng() % 10);
        flags[i] = (uint8_t)(r < 3 ? 0 : r < 9 ? rng_range(1, 7) : (int)(rng() & 0xFF));
        put1(buf, &n, cap, flags[i]);
    }
    for( int i = 0; i < count; i++ )
    {
        if( flags[i] == 0 )
            continue;
        for( int bit = 1; bit <= 4; bit <<= 1 )
            if( flags[i] & bit )
                put_smart1or2s(
                    buf, &n, cap,
                    rng() % 2 ? rng_range(-64, 63) : rng_range(-16384, 16383));
    }
    assert(n <= cap);
    return n;
}

/* What the decoders' header asserts would say: both read the header the same
 * way, so the frame is one they abort on exactly when this is true. */
static bool
frame_header_aborts(const struct bytes* b, int fi, const struct RSCache_Dat2Framemap* fm)
{
    struct RSCache_Buffer buf = { .data = b->exact, .size = (uint32_t)b->size, .position = 0 };
    if( fi == 1 )
        (void)g1(&buf);
    int id = g2_12(&buf);
    int length = g1(&buf);
    return id != fm->id || length > fm->length;
}

/* ================================================================ fork === */

static int g_forks = 0;

/* Exit status of `which` (0 old, 1 new) decoding `b` as form `fi`. */
static int
frame_decode_status(int which, const struct bytes* b, int fi, struct RSCache_Dat2Framemap* fm)
{
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        /* The abort message is expected; keep the log readable. */
        if( !freopen("/dev/null", "w", stderr) )
            _exit(97);
        struct RSCache_Dat2Frame* f =
            which == 0 ? Old_Dat2FrameNewDecodeCodec(
                             7, fm, (char*)b->slack, b->size, FRAME_CODECS[fi])
                       : RSCache_Dat2FrameNewDecodeForm(
                             FRAME_FORMS[fi], 7, fm, (char*)b->exact, b->size);
        _exit(f ? 0 : 1);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    g_forks++;
    if( WIFSIGNALED(status) )
        return 1000 + WTERMSIG(status);
    return WEXITSTATUS(status);
}

/* ======================================================= (b) framemaps === */

static void
framemap_compare_encodes(const struct RSCache_Dat2Framemap* def)
{
    uint8_t a[4096];
    uint8_t c[4096];
    for( int k = 0; k < FRAMEMAP_FORM_COUNT; k++ )
    {
        uint32_t ob = Old_Dat2FramemapEncodeBoundCodec(def, FRAMEMAP_CODECS[k]);
        uint32_t nb = RSCache_Dat2FramemapEncodeBoundForm(FRAMEMAP_FORMS[k], def);
        RSCACHE_CHECK_EQ(ob, nb);
        uint32_t caps[2] = { ob, ob > 0 ? ob - 1 : 0 };
        for( int ci = 0; ci < 2; ci++ )
        {
            if( caps[ci] > sizeof(a) )
                continue;
            memset(a, 0xAA, sizeof(a));
            memset(c, 0xAA, sizeof(c));
            uint32_t on = Old_Dat2FramemapEncodeCodec(def, FRAMEMAP_CODECS[k], a, caps[ci]);
            uint32_t nn = RSCache_Dat2FramemapEncodeForm(FRAMEMAP_FORMS[k], def, c, caps[ci]);
            RSCACHE_CHECK_EQ(on, nn);
            RSCACHE_CHECK(memcmp(a, c, sizeof(a)) == 0);
        }
    }
    RSCACHE_CHECK_EQ(Old_Dat2FramemapEncodeBound(def), RSCache_Dat2FramemapEncodeBound(def));
    memset(a, 0xAA, sizeof(a));
    memset(c, 0xAA, sizeof(c));
    uint32_t cap = Old_Dat2FramemapEncodeBound(def);
    if( cap <= sizeof(a) )
    {
        RSCACHE_CHECK_EQ(
            Old_Dat2FramemapEncode(def, a, cap), RSCache_Dat2FramemapEncode(def, c, cap));
        RSCACHE_CHECK(memcmp(a, c, sizeof(a)) == 0);
    }
}

/*
 * EXEMPTION (F4): a framemap that runs short -- a count, a group or a bone
 * past the end of the file -- was returned by the old decoder, its missing
 * bytes read as zeros (or, after a short u16, as the byte the u16 could not
 * take); the new decoder refuses it (NULL). Only that direction, only for
 * input that is not a whole record of this form, and only when the file
 * really is short: decoded with zeros appended, the layout's own fields
 * (count, types, actors, masks, group lengths, bones) need more bytes than
 * there are.
 */
static int g_f4_refused = 0;

static bool
framemap_f4(
    const struct RSCache_FramemapForm* form,
    const struct bytes* b,
    int id,
    bool complete,
    const struct RSCache_Dat2Framemap* o,
    const struct RSCache_Dat2Framemap* n)
{
    if( complete || !o || n )
        return false;
    /* Room for the largest framemap there is: 255 transforms of 255 bones,
     * an actor byte and a mask each. */
    int pad = 1 + 255 * 4 + 255 * 255;
    uint8_t* padded = calloc((size_t)(b->size + pad), 1);
    assert(padded);
    if( b->size > 0 )
        memcpy(padded, b->exact, (size_t)b->size);
    struct RSCache_Dat2Framemap* z =
        RSCache_Dat2FramemapNewDecodeForm(form, id, (char*)padded, b->size + pad);
    free(padded);
    long need = -1;
    if( z )
    {
        need = 1 + 2L * z->length;
        if( z->has_transform_actor )
            need += z->length;
        if( z->has_masks )
            need += 2L * z->length;
        for( int i = 0; i < z->length; i++ )
            need += z->bone_groups_lengths[i];
    }
    RSCache_Dat2FramemapFree(z);
    bool is_short = need > b->size;
    if( is_short )
        g_f4_refused++;
    return is_short;
}

/* Decode `b` as every framemap form, old and new; compare; compare encodes. */
static void
framemap_compare_bytes(const struct bytes* b, int id, int complete_form)
{
    bool complete = false;
    for( int k = 0; k < FRAMEMAP_FORM_COUNT; k++ )
    {
        complete = k == complete_form;
        struct RSCache_Dat2Framemap* o =
            Old_Dat2FramemapNewDecodeCodec(id, (char*)b->slack, b->size, FRAMEMAP_CODECS[k]);
        struct RSCache_Dat2Framemap* n =
            RSCache_Dat2FramemapNewDecodeForm(FRAMEMAP_FORMS[k], id, (char*)b->exact, b->size);
        RSCACHE_CHECK(framemap_eq(o, n) || framemap_f4(FRAMEMAP_FORMS[k], b, id, complete, o, n));
        if( o && n )
            framemap_compare_encodes(n);
        Old_Dat2FramemapFree(o);
        RSCache_Dat2FramemapFree(n);
    }
    complete = complete_form == 0; /* the archive entry points read framemap_v1 */
    struct RSCache_Dat2Framemap* o = Old_Dat2FramemapNewDecode2(id, (char*)b->slack, b->size);
    struct RSCache_Dat2Framemap* n = RSCache_Dat2FramemapNewDecode2(id, (char*)b->exact, b->size);
    RSCACHE_CHECK(framemap_eq(o, n) || framemap_f4(&RSCACHE_FRAMEMAP_V1, b, id, complete, o, n));
    Old_Dat2FramemapFree(o);
    RSCache_Dat2FramemapFree(n);

    struct RSCache_Dat2DiskArchive ao;
    struct RSCache_Dat2DiskArchive an;
    memset(&ao, 0, sizeof(ao));
    memset(&an, 0, sizeof(an));
    ao.data = (char*)b->slack;
    ao.data_size = b->size;
    an.data = (char*)b->exact;
    an.data_size = b->size;
    o = Old_Dat2FramemapNewFromArchive(&ao, id);
    n = RSCache_Dat2FramemapNewFromArchive(&an, id);
    RSCACHE_CHECK(framemap_eq(o, n) || framemap_f4(&RSCACHE_FRAMEMAP_V1, b, id, complete, o, n));
    Old_Dat2FramemapFree(o);
    RSCache_Dat2FramemapFree(n);

    if( b->size >= 2 )
        RSCACHE_CHECK_EQ(
            Old_Dat2FramemapIdFromFrameArchive((char*)b->slack, b->size),
            RSCache_Dat2FramemapIdFromFrameArchive((char*)b->exact, b->size));
}

static void
test_framemaps(void)
{
    RSCACHE_TEST_GROUP("(b) framemaps: generated, truncated, corrupted, random");

    uint8_t buf[2048];
    for( int round = 0; round < 1500; round++ )
    {
        int k = round % FRAMEMAP_FORM_COUNT;
        int n = gen_framemap(buf, (int)sizeof(buf), k);
        struct bytes b = bytes_make(buf, n);
        framemap_compare_bytes(&b, round, k);
        bytes_free(&b);

        /* Truncations: every length for a few, a sample for the rest. */
        int step = round < 30 ? 1 : (n / 6 + 1);
        for( int cut = 0; cut < n; cut += step )
        {
            struct bytes t = bytes_make(buf, cut);
            framemap_compare_bytes(&t, round, -1);
            bytes_free(&t);
        }

        /* Corruptions. */
        for( int c = 0; c < 4 && n > 0; c++ )
        {
            uint8_t mutated[2048];
            memcpy(mutated, buf, (size_t)n);
            int flips = rng_range(1, 4);
            for( int f = 0; f < flips; f++ )
                mutated[rng() % (uint32_t)n] = (uint8_t)rng();
            struct bytes m = bytes_make(mutated, n);
            framemap_compare_bytes(&m, round, -1);
            bytes_free(&m);
        }
    }
    for( int round = 0; round < 1500; round++ )
    {
        int n = rng_range(0, 300);
        for( int i = 0; i < n; i++ )
            buf[i] = (uint8_t)rng();
        struct bytes b = bytes_make(buf, n);
        framemap_compare_bytes(&b, round, -1);
        bytes_free(&b);
    }
    printf("  framemaps: %d short inputs the old decoded as zeros, now refused (F4, exempt)\n",
           g_f4_refused);
}

/* ========================================================== (c) frames === */

/*
 * Both frame encoders assert (in psmart1or2s) when a value, shifted back to the
 * wire's precision, leaves the smart's range: frame_v2 widens ORIGIN/TRANSLATE
 * by 2 bits and ROTATE by 4, so a frame decoded as v1 can hold values v2 cannot
 * write. This says whether encoding `def` as form `fi` against `fm` reaches
 * that assert; those encodes run in forked children on both sides.
 */
static bool
frame_encode_aborts(
    const struct RSCache_Dat2Frame* def,
    int fi,
    const struct RSCache_Dat2Framemap* fm)
{
    static const int shift_v2[] = { 2, 2, 4 };
    if( fi != 1 || !fm )
        return false;
    for( int i = 0; i < def->translator_count; i++ )
    {
        if( def->synthesized[i] )
            continue;
        int bone = def->index_frame_ids[i];
        if( bone < 0 || bone >= def->flag_count || bone >= fm->length )
            return false; /* rejected before any value is written */
        int type = fm->types[bone];
        int shift = (type >= 0 && type < 3) ? shift_v2[type] : 0;
        int flags = def->bone_flags[bone];
        int v[3] = { def->translator_arg_x[i], def->translator_arg_y[i], def->translator_arg_z[i] };
        for( int k = 0; k < 3; k++ )
        {
            if( !(flags & (1 << k)) )
                continue;
            long long w = (long long)v[k] * (1ll << shift);
            if( w < -16384 || w > 16383 )
                return true;
        }
    }
    return false;
}

static int g_encode_aborts = 0;

static int
frame_encode_status(
    int which,
    const struct RSCache_Dat2Frame* def,
    int fi,
    const struct RSCache_Dat2Framemap* fm,
    uint32_t cap)
{
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        if( !freopen("/dev/null", "w", stderr) )
            _exit(97);
        uint8_t out[4096];
        uint32_t n = which == 0 ? Old_Dat2FrameEncodeCodec(def, FRAME_CODECS[fi], fm, out, cap)
                                : RSCache_Dat2FrameEncodeForm(FRAME_FORMS[fi], def, fm, out, cap);
        _exit(n ? 0 : 1);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    g_forks++;
    if( WIFSIGNALED(status) )
        return 1000 + WTERMSIG(status);
    return WEXITSTATUS(status);
}

/*
 * EXEMPTION (D3): the new encoder refused (0) a frame the old one wrote, and
 * what the old one wrote does not read back as that frame -- a framemap id or
 * flag count past its byte width, cut to its low bits. Those are the misfits
 * the writers now refuse. (A frame whose old bytes do read back is not
 * exempt: refusing it would be a bug.)
 */
static int g_d3_refused = 0;

static bool
frame_d3_refused(
    const struct RSCache_Dat2Frame* def,
    int fi,
    const struct RSCache_Dat2Framemap* fm,
    uint32_t on,
    uint32_t nn,
    const uint8_t* old_bytes)
{
    if( nn != 0 || on == 0 )
        return false;
    if( !fm )
        return false;
    struct RSCache_Dat2Frame* back = RSCache_Dat2FrameNewDecodeForm(
        FRAME_FORMS[fi], def->_id, (struct RSCache_Dat2Framemap*)fm, (char*)old_bytes, (int)on);
    bool lossy = !back || back->framemap_id != def->framemap_id ||
                 back->flag_count != def->flag_count ||
                 back->translator_count != def->translator_count;
    for( int i = 0; !lossy && i < def->translator_count; i++ )
        lossy = back->index_frame_ids[i] != def->index_frame_ids[i] ||
                back->translator_arg_x[i] != def->translator_arg_x[i] ||
                back->translator_arg_y[i] != def->translator_arg_y[i] ||
                back->translator_arg_z[i] != def->translator_arg_z[i];
    RSCache_Dat2FrameFree(back);
    if( lossy )
        g_d3_refused++;
    return lossy;
}

static int g_frame_f5 = 0;

/*
 * EXEMPTION (F5): bytes after the value stream. The old decoder rejected such
 * a frame; the reference client ignores them, and the new decoder keeps them
 * (`trailing`) and writes them back. The frame without them must be what the
 * old decoder makes of the bytes without them, and encode as the old encoder
 * does; with them the new encoder appends them verbatim.
 */
static struct RSCache_Dat2Frame*
frame_f5_old(
    const struct bytes* b,
    int fi,
    struct RSCache_Dat2Framemap* fm,
    const struct RSCache_Dat2Frame* n)
{
    if( !n || n->trailing_size <= 0 || n->trailing_size > b->size )
        return NULL;
    RSCACHE_CHECK(memcmp(n->trailing, b->exact + b->size - n->trailing_size,
                         (size_t)n->trailing_size) == 0);
    g_frame_f5++;
    struct bytes cut = bytes_make(b->exact, b->size - n->trailing_size);
    struct RSCache_Dat2Frame* o =
        Old_Dat2FrameNewDecodeCodec(n->_id, fm, (char*)cut.slack, cut.size, FRAME_CODECS[fi]);
    bytes_free(&cut);
    return o;
}

static void frame_compare_encodes_body(
    const struct RSCache_Dat2Frame* def, const struct RSCache_Dat2Framemap* fm);

static void
frame_compare_encodes(const struct RSCache_Dat2Frame* def, const struct RSCache_Dat2Framemap* fm)
{
    if( def->trailing_size <= 0 )
    {
        frame_compare_encodes_body(def, fm);
        return;
    }
    /* EXEMPTION (F5), as above. */
    struct RSCache_Dat2Frame stripped = *def;
    stripped.trailing = NULL;
    stripped.trailing_size = 0;
    frame_compare_encodes_body(&stripped, fm);
    uint8_t a[8192];
    uint8_t c[8192];
    for( int fi = 0; fi < FRAME_FORM_COUNT; fi++ )
    {
        uint32_t sb = RSCache_Dat2FrameEncodeBoundForm(FRAME_FORMS[fi], &stripped);
        uint32_t nb = RSCache_Dat2FrameEncodeBoundForm(FRAME_FORMS[fi], def);
        RSCACHE_CHECK_EQ(nb, sb + (uint32_t)def->trailing_size);
        if( nb > sizeof(c) )
            continue;
        uint32_t sn = RSCache_Dat2FrameEncodeForm(FRAME_FORMS[fi], &stripped, fm, a, sb);
        uint32_t nn = RSCache_Dat2FrameEncodeForm(FRAME_FORMS[fi], def, fm, c, nb);
        if( sn == 0 )
        {
            RSCACHE_CHECK_EQ(nn, 0u);
            continue;
        }
        RSCACHE_CHECK_EQ(nn, sn + (uint32_t)def->trailing_size);
        RSCACHE_CHECK(memcmp(a, c, sn) == 0);
        RSCACHE_CHECK(memcmp(c + sn, def->trailing, (size_t)def->trailing_size) == 0);
    }
}

static void
frame_compare_encodes_body(
    const struct RSCache_Dat2Frame* def, const struct RSCache_Dat2Framemap* fm)
{
    uint8_t a[4096];
    uint8_t c[4096];
    for( int fi = 0; fi < FRAME_FORM_COUNT; fi++ )
    {
        uint32_t ob = Old_Dat2FrameEncodeBoundCodec(def, FRAME_CODECS[fi]);
        uint32_t nb = RSCache_Dat2FrameEncodeBoundForm(FRAME_FORMS[fi], def);
        RSCACHE_CHECK_EQ(ob, nb);
        for( int with_fm = 0; with_fm < 2; with_fm++ )
        {
            uint32_t caps[2] = { ob, ob > 0 ? ob - 1 : 0 };
            for( int ci = 0; ci < 2; ci++ )
            {
                if( caps[ci] > sizeof(a) )
                    continue;
                if( with_fm && frame_encode_aborts(def, fi, fm) )
                {
                    /* EXEMPTION (F2): the old encoder asserted in the writer;
                     * the new one refuses the frame (0), writing nothing. */
                    if( g_encode_aborts < 300 )
                    {
                        /* (or refused, one byte short of its bound) */
                        int os = frame_encode_status(0, def, fi, fm, caps[ci]);
                        RSCACHE_CHECK(os == 1000 + SIGABRT || os == 1);
                        g_encode_aborts++;
                    }
                    memset(c, 0xAA, sizeof(c));
                    RSCACHE_CHECK_EQ(RSCache_Dat2FrameEncodeForm(FRAME_FORMS[fi], def, fm, c, caps[ci]), 0u);
                    continue;
                }
                memset(a, 0xAA, sizeof(a));
                memset(c, 0xAA, sizeof(c));
                uint32_t on = Old_Dat2FrameEncodeCodec(
                    def, FRAME_CODECS[fi], with_fm ? fm : NULL, a, caps[ci]);
                uint32_t nn = RSCache_Dat2FrameEncodeForm(
                    FRAME_FORMS[fi], def, with_fm ? fm : NULL, c, caps[ci]);
                if( frame_d3_refused(def, fi, fm, on, nn, a) )
                    continue;
                RSCACHE_CHECK_EQ(on, nn);
                /* EXEMPTION (F2): a refused frame is refused before anything
                 * is written; the old encoder could stop part way. */
                if( on > 0 )
                    RSCACHE_CHECK(memcmp(a, c, sizeof(a)) == 0);
            }
        }
    }
    RSCACHE_CHECK_EQ(Old_Dat2FrameEncodeBound(def), RSCache_Dat2FrameEncodeBound(def));
    uint32_t cap = Old_Dat2FrameEncodeBound(def);
    if( cap <= sizeof(a) )
    {
        memset(a, 0xAA, sizeof(a));
        memset(c, 0xAA, sizeof(c));
        uint32_t on = Old_Dat2FrameEncode(def, a, cap);
        uint32_t nn = RSCache_Dat2FrameEncode(def, c, cap);
        if( !frame_d3_refused(def, 0, fm, on, nn, a) )
        {
            RSCACHE_CHECK_EQ(on, nn);
            if( on > 0 ) /* EXEMPTION (F2), as above */
                RSCACHE_CHECK(memcmp(a, c, sizeof(a)) == 0);
        }
    }
}

static int g_frame_aborts = 0;
static int g_frame_rejects = 0;
static int g_frame_decodes = 0;

/* Decode `b` as frame form `fi` old and new against `fm`; compare. */
static int g_frame_f1 = 0;
static int g_frame_f4 = 0;

static void
frame_compare_bytes(
    const struct bytes* b,
    int fi,
    struct RSCache_Dat2Framemap* fm,
    bool fork_ok,
    bool complete)
{
    if( b->size >= 2 + fi )
        RSCACHE_CHECK_EQ(
            Old_Dat2FrameFramemapIdFromFileCodec((char*)b->slack, b->size, FRAME_CODECS[fi]),
            RSCache_Dat2FrameFramemapIdFromFileForm(FRAME_FORMS[fi], (char*)b->exact, b->size));

    if( frame_header_aborts(b, fi, fm) )
    {
        /* EXEMPTION (F1): the old decoder asserted on a header naming another
         * framemap or more flag bytes than the framemap has; the new one
         * refuses the file (NULL). */
        struct RSCache_Dat2Frame* refused =
            RSCache_Dat2FrameNewDecodeForm(FRAME_FORMS[fi], 7, fm, (char*)b->exact, b->size);
        RSCACHE_CHECK(refused == NULL);
        RSCache_Dat2FrameFree(refused);
        g_frame_f1++;
        if( !fork_ok )
            return;
        int os = frame_decode_status(0, b, fi, fm);
        RSCACHE_CHECK_EQ(os, 1000 + SIGABRT);
        g_frame_aborts++;
        return;
    }

    struct RSCache_Dat2Frame* o =
        Old_Dat2FrameNewDecodeCodec(7, fm, (char*)b->slack, b->size, FRAME_CODECS[fi]);
    struct RSCache_Dat2Frame* n =
        RSCache_Dat2FrameNewDecodeForm(FRAME_FORMS[fi], 7, fm, (char*)b->exact, b->size);
    /* EXEMPTION (F4): a file whose value stream runs short -- a read latched
     * past the end while the cursor still came to rest on it -- was a frame
     * of zeros to the old decoder; the new one refuses it. Never a whole
     * generated frame (`complete`), and only old-accepted / new-refused. */
    if( !complete && o && !n )
    {
        g_frame_f4++;
        Old_Dat2FrameFree(o);
        o = NULL;
    }
    if( !o && n && n->trailing_size > 0 )
        o = frame_f5_old(b, fi, fm, n);
    RSCACHE_CHECK(frame_eq(o, n));
    if( n )
    {
        g_frame_decodes++;
        frame_compare_encodes(n, fm);
    }
    else
        g_frame_rejects++;
    Old_Dat2FrameFree(o);
    RSCache_Dat2FrameFree(n);

    if( fi == 0 )
    {
        o = Old_Dat2FrameNewDecode2(7, fm, (char*)b->slack, b->size);
        n = RSCache_Dat2FrameNewDecode2(7, fm, (char*)b->exact, b->size);
        if( !complete && o && !n ) /* EXEMPTION (F4), as above */
        {
            Old_Dat2FrameFree(o);
            o = NULL;
        }
        if( !o && n && n->trailing_size > 0 ) /* EXEMPTION (F5), as above */
            o = frame_f5_old(b, 0, fm, n);
        RSCACHE_CHECK(frame_eq(o, n));
        Old_Dat2FrameFree(o);
        RSCache_Dat2FrameFree(n);
        if( b->size >= 2 )
            RSCACHE_CHECK_EQ(
                Old_Dat2FrameFramemapIdFromFile((char*)b->slack, b->size),
                RSCache_Dat2FrameFramemapIdFromFile((char*)b->exact, b->size));
    }
}

static struct RSCache_Dat2Framemap*
random_framemap(int id)
{
    uint8_t buf[2048];
    int n = gen_framemap(buf, (int)sizeof(buf), 0);
    struct RSCache_Dat2Framemap* fm = RSCache_Dat2FramemapNewDecodeForm(
        &RSCACHE_FRAMEMAP_V1, id, (char*)buf, n);
    assert(fm);
    return fm;
}

static void
test_frames(void)
{
    RSCACHE_TEST_GROUP("(c) frames: generated, truncated, corrupted, random");

    uint8_t buf[4096];
    for( int round = 0; round < 2000; round++ )
    {
        int fi = round % FRAME_FORM_COUNT;
        struct RSCache_Dat2Framemap* fm = random_framemap(rng_range(0, 0xFFFF));
        int n = gen_frame(buf, (int)sizeof(buf), fi, fm);
        struct bytes b = bytes_make(buf, n);
        frame_compare_bytes(&b, fi, fm, true, true);
        /* The same bytes read as the other form. */
        frame_compare_bytes(&b, 1 - fi, fm, round % 8 == 0, false);
        bytes_free(&b);

        int step = round < 20 ? 1 : (n / 5 + 1);
        for( int cut = 0; cut < n; cut += step )
        {
            struct bytes t = bytes_make(buf, cut);
            frame_compare_bytes(&t, fi, fm, round % 16 == 0, false);
            bytes_free(&t);
        }

        for( int c = 0; c < 4 && n > 0; c++ )
        {
            uint8_t mutated[4096];
            memcpy(mutated, buf, (size_t)n);
            /* Leave the header alone most of the time, or nearly everything
             * is an abort. */
            int lo = (c == 0) ? 0 : 3 + fi;
            if( lo >= n )
                lo = 0;
            int flips = rng_range(1, 3);
            for( int f = 0; f < flips; f++ )
                mutated[lo + (int)(rng() % (uint32_t)(n - lo))] = (uint8_t)rng();
            struct bytes m = bytes_make(mutated, n);
            frame_compare_bytes(&m, fi, fm, round % 4 == 0, false);
            bytes_free(&m);
        }
        RSCache_Dat2FramemapFree(fm);
    }

    /* Random bytes behind a right header (and some with none). */
    for( int round = 0; round < 1500; round++ )
    {
        int fi = round % FRAME_FORM_COUNT;
        struct RSCache_Dat2Framemap* fm = random_framemap(rng_range(0, 0xFFFF));
        int n = rng_range(0, 200);
        for( int i = 0; i < n; i++ )
            buf[i] = (uint8_t)rng();
        if( round % 10 != 0 && n >= 3 + fi )
        {
            buf[fi] = (uint8_t)(fm->id >> 8);
            buf[fi + 1] = (uint8_t)fm->id;
            buf[fi + 2] = (uint8_t)(fm->length > 0 ? rng() % (uint32_t)(fm->length + 1) : 0);
        }
        struct bytes b = bytes_make(buf, n);
        frame_compare_bytes(&b, fi, fm, round % 10 == 0, false);
        bytes_free(&b);
        RSCache_Dat2FramemapFree(fm);
    }

    /* Hand-made records the encoders reject or must not trip on: bone indices
     * outside the flag stream or the framemap, missing arrays. */
    for( int round = 0; round < 600; round++ )
    {
        struct RSCache_Dat2Framemap* fm = random_framemap(rng_range(0, 0xFFFF));
        int n = gen_frame(buf, (int)sizeof(buf), 0, fm);
        struct RSCache_Dat2Frame* f =
            RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V1, 7, fm, (char*)buf, n);
        if( f && f->translator_count > 0 )
        {
            int which = (int)(rng() % 3);
            if( which == 0 )
                f->index_frame_ids[rng() % (uint32_t)f->translator_count] = rng_range(-3, 300);
            else if( which == 1 )
                f->flag_count = f->flag_count > 0 ? (int)(rng() % (uint32_t)f->flag_count) : 0;
            else
            {
                struct RSCache_Dat2Framemap shorter = *fm;
                shorter.length = fm->length > 0 ? (int)(rng() % (uint32_t)fm->length) : 0;
                frame_compare_encodes(f, &shorter);
            }
            frame_compare_encodes(f, fm);
        }
        RSCache_Dat2FrameFree(f);
        RSCache_Dat2FramemapFree(fm);
    }

    printf("  frames: %d decoded, %d rejected, %d aborted (old; refused by the new: F1, %d "
           "in all); %d encodes aborted (old; refused by the new: F2); %d short files the old "
           "read as zeros (F4), %d encodes refused where the old bytes were lossy (D3); %d with "
           "trailing bytes kept (F5); %d forks\n",
           g_frame_decodes, g_frame_rejects, g_frame_aborts, g_frame_f1, g_encode_aborts,
           g_frame_f4, g_d3_refused, g_frame_f5, g_forks);
    RSCACHE_CHECK(g_frame_decodes > 1000);
    RSCACHE_CHECK(g_frame_rejects > 100);
    RSCACHE_CHECK(g_frame_aborts > 50);
}

/* ======================================= (d) slots and profile entry points === */

static void
test_profiles(void)
{
    RSCACHE_TEST_GROUP("(d) slots == pins; profile entry points old == new per table");

    uint8_t buf[4096];
    uint8_t a[4096];
    uint8_t c[4096];
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        const struct RSCache_Rev* t = rscache_revs[i];
        const struct anim_pin* pin = anim_pin_for(t->name);
        if( !pin )
            continue;
        RSCACHE_CHECK(t->anim.frame == FRAME_FORMS[pin->frame - 1]);
        RSCACHE_CHECK(t->anim.framemap == FRAMEMAP_FORMS[pin->framemap - 1]);

        struct RSCache pn = profile_for(t);
        struct RSCacheOracle po = anim_oracle_pins(pn);
        RSCACHE_CHECK(RSCache_ProfileRev(&pn) == t);

        for( int round = 0; round < 40; round++ )
        {
            /* Framemap in this table's layout. */
            int n = gen_framemap(buf, (int)sizeof(buf), pin->framemap - 1);
            struct bytes b = bytes_make(buf, n);
            struct RSCache_Dat2Framemap* o =
                Old_Dat2FramemapNewDecodeProfile(&po, 3, (char*)b.slack, b.size);
            struct RSCache_Dat2Framemap* fm =
                RSCache_Dat2FramemapNewDecodeProfile(&pn, 3, (char*)b.exact, b.size);
            RSCACHE_CHECK(framemap_eq(o, fm));
            struct RSCache_Dat2DiskArchive ao;
            struct RSCache_Dat2DiskArchive an;
            memset(&ao, 0, sizeof(ao));
            memset(&an, 0, sizeof(an));
            ao.data = (char*)b.slack;
            ao.data_size = b.size;
            an.data = (char*)b.exact;
            an.data_size = b.size;
            struct RSCache_Dat2Framemap* o2 = Old_Dat2FramemapNewFromArchiveProfile(&po, &ao, 3);
            struct RSCache_Dat2Framemap* n2 = RSCache_Dat2FramemapNewFromArchiveProfile(&pn, &an, 3);
            RSCACHE_CHECK(framemap_eq(o2, n2));
            Old_Dat2FramemapFree(o2);
            RSCache_Dat2FramemapFree(n2);

            uint32_t ob = Old_Dat2FramemapEncodeBoundCodec(fm, Old_Dat2FramemapCodecVersion(&po));
            RSCACHE_CHECK_EQ(ob, RSCache_Dat2FramemapEncodeBoundProfile(&pn, fm));
            memset(a, 0xAA, sizeof(a));
            memset(c, 0xAA, sizeof(c));
            RSCACHE_CHECK_EQ(
                Old_Dat2FramemapEncodeCodec(fm, Old_Dat2FramemapCodecVersion(&po), a, ob),
                RSCache_Dat2FramemapEncodeProfile(&pn, fm, c, ob));
            RSCACHE_CHECK(memcmp(a, c, sizeof(a)) == 0);
            Old_Dat2FramemapFree(o);
            bytes_free(&b);

            /* Frame in this table's layout against it. */
            int fi = pin->frame - 1;
            n = gen_frame(buf, (int)sizeof(buf), fi, fm);
            b = bytes_make(buf, n);
            RSCACHE_CHECK_EQ(
                Old_Dat2FrameFramemapIdFromFileProfile(&po, (char*)b.slack, b.size),
                RSCache_Dat2FrameFramemapIdFromFileProfile(&pn, (char*)b.exact, b.size));
            struct RSCache_Dat2Frame* of =
                Old_Dat2FrameNewDecodeProfile(&po, 9, fm, (char*)b.slack, b.size);
            struct RSCache_Dat2Frame* nf =
                RSCache_Dat2FrameNewDecodeProfile(&pn, 9, fm, (char*)b.exact, b.size);
            RSCACHE_CHECK(frame_eq(of, nf));
            if( nf )
            {
                uint32_t fb = Old_Dat2FrameEncodeBoundCodec(nf, Old_Dat2FrameCodecVersion(&po));
                RSCACHE_CHECK_EQ(fb, RSCache_Dat2FrameEncodeBoundProfile(&pn, nf));
                memset(a, 0xAA, sizeof(a));
                memset(c, 0xAA, sizeof(c));
                if( !frame_encode_aborts(nf, fi, fm) )
                {
                    uint32_t on =
                        Old_Dat2FrameEncodeCodec(nf, Old_Dat2FrameCodecVersion(&po), fm, a, fb);
                    RSCACHE_CHECK_EQ(on, RSCache_Dat2FrameEncodeProfile(&pn, nf, fm, c, fb));
                    RSCACHE_CHECK(memcmp(a, c, sizeof(a)) == 0);
                    /* A generated frame_v1 re-encodes to its own bytes (frame_v2
                     * drops the low bits its precision shift discards). */
                    if( fi == 0 )
                    {
                        RSCACHE_CHECK_EQ(on, (uint32_t)n);
                        RSCACHE_CHECK(on == (uint32_t)n && memcmp(c, buf, (size_t)n) == 0);
                    }
                }
            }
            Old_Dat2FrameFree(of);
            RSCache_Dat2FrameFree(nf);
            bytes_free(&b);
            RSCache_Dat2FramemapFree(fm);
        }
    }
}

/* ============================================ (e) real OldSchool caches === */

/*
 * Every frame, framemap, animaya and skeletal base of a real dat2 cache,
 * through the oracle and the forms. Frames and framemaps: old == new decode
 * and encode, and the new encode is the file's bytes (exact consumption: a
 * frame decode only succeeds when its value stream ends at the file's end, a
 * framemap keeps every byte past its groups as its tail). Animaya and skeletal
 * bases have one layout and were not changed (src/datatypes/dat2_animaya.c,
 * dat2_skeletalbase.c are as at 290fbfdb): they are decoded and counted.
 */
struct corpus_counts
{
    int framemaps, framemaps_eq, framemaps_exact;
    int frames, frames_eq, frames_exact, frames_null, frames_no_map, frames_f1, frames_f5;
    int animayas, animayas_ok;
    int skeletal, skeletal_ok;
};

static struct RSCache_Dat2Framemap*
corpus_framemap(struct RSCache_Dat2Disk* disk, const struct RSCache* p, int skel_table, int id,
                struct RSCache_Dat2Framemap** cache, int cache_len)
{
    if( id < 0 || id >= cache_len )
        return NULL;
    if( cache[id] )
        return cache[id];
    struct RSCache_Dat2DiskArchive* a = RSCache_Dat2DiskArchiveNewLoad(disk, skel_table, id);
    if( !a )
        return NULL;
    cache[id] = RSCache_Dat2FramemapNewDecodeProfile(p, id, a->data, a->data_size);
    RSCache_Dat2DiskArchiveFree(a);
    return cache[id];
}

static void
corpus_one(const char* dir, const char* profile_name)
{
    struct RSCache p;
    if( !RSCache_ProfileByName(profile_name, &p) )
    {
        printf("  %s: no profile\n", profile_name);
        return;
    }
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    if( !disk )
    {
        printf("  %s: no cache at %s, skipped\n", profile_name, dir);
        return;
    }
    RSCache_Dat2DiskSetProfile(disk, &p);
    struct RSCacheOracle po = anim_oracle_pins(p);
    struct corpus_counts c;
    memset(&c, 0, sizeof(c));

    int skel_table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SKELETONS);
    int anim_table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_ANIMATIONS);
    int maya_table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_ANIMAYAS);
    enum { FM_CACHE = 1 << 16 };
    struct RSCache_Dat2Framemap** fms = calloc(FM_CACHE, sizeof(*fms));
    assert(fms);
    static uint8_t a[1 << 20];
    static uint8_t b[1 << 20];

    /* Framemaps (and the skeletal bases in their tails). */
    struct RSCache_ReferenceTable* rt = RSCache_Dat2DiskReferenceTable(disk, skel_table);
    for( int i = 0; rt && i < rt->id_count; i++ )
    {
        int id = rt->ids[i];
        struct RSCache_Dat2DiskArchive* ar = RSCache_Dat2DiskArchiveNewLoad(disk, skel_table, id);
        if( !ar )
            continue;
        c.framemaps++;
        struct RSCache_Dat2Framemap* o =
            Old_Dat2FramemapNewDecodeProfile(&po, id, ar->data, ar->data_size);
        struct RSCache_Dat2Framemap* n =
            RSCache_Dat2FramemapNewDecodeProfile(&p, id, ar->data, ar->data_size);
        bool eq = framemap_eq(o, n);
        uint32_t ob = Old_Dat2FramemapEncodeBound(o);
        uint32_t nb = RSCache_Dat2FramemapEncodeBound(n);
        if( eq && ob == nb && nb <= sizeof(a) )
        {
            uint32_t on = Old_Dat2FramemapEncodeCodec(o, Old_Dat2FramemapCodecVersion(&po), a, ob);
            uint32_t nn = RSCache_Dat2FramemapEncodeProfile(&p, n, b, nb);
            eq = on == nn && memcmp(a, b, nn) == 0;
            if( nn == (uint32_t)ar->data_size && memcmp(b, ar->data, nn) == 0 )
                c.framemaps_exact++;
        }
        else
            eq = false;
        if( eq )
            c.framemaps_eq++;
        if( n->tail_size > 0 )
        {
            c.skeletal++;
            struct RSCache_Dat2SkeletalBase* sb = RSCache_Dat2SkeletalBaseNewFromFramemap(n);
            if( sb )
                c.skeletal_ok++;
            RSCache_Dat2SkeletalBaseFree(sb);
        }
        Old_Dat2FramemapFree(o);
        if( id >= 0 && id < FM_CACHE && !fms[id] )
            fms[id] = n;
        else
            RSCache_Dat2FramemapFree(n);
        RSCache_Dat2DiskArchiveFree(ar);
    }

    /* Frames. */
    rt = RSCache_Dat2DiskReferenceTable(disk, anim_table);
    for( int i = 0; rt && i < rt->id_count; i++ )
    {
        int arch = rt->ids[i];
        struct RSCache_Dat2DiskArchive* ar = RSCache_Dat2DiskArchiveNewLoad(disk, anim_table, arch);
        if( !ar )
            continue;
        if( !RSCache_Dat2DiskArchiveInitMetadata(disk, ar) )
        {
            RSCache_Dat2DiskArchiveFree(ar);
            continue;
        }
        struct RSCache_FileList* fl =
            RSCache_FileListNewFromDecode(ar->data, ar->data_size, ar->file_count);
        for( int f = 0; fl && f < fl->file_count; f++ )
        {
            if( fl->file_sizes[f] <= 0 )
                continue;
            c.frames++;
            char* data = fl->files[f];
            int size = fl->file_sizes[f];
            int ofm = Old_Dat2FrameFramemapIdFromFileProfile(&po, data, size);
            int nfm = RSCache_Dat2FrameFramemapIdFromFileProfile(&p, data, size);
            struct RSCache_Dat2Framemap* fm =
                ofm == nfm ? corpus_framemap(disk, &p, skel_table, nfm, fms, FM_CACHE) : NULL;
            if( !fm )
            {
                c.frames_no_map++;
                continue;
            }
            struct bytes bb = bytes_make((const uint8_t*)data, size);
            int fi = RSCache_ProfileRev(&p)->anim.frame == &RSCACHE_FRAME_V2;
            if( frame_header_aborts(&bb, fi, fm) )
            {
                /* EXEMPTION (F1): the old decoder asserts on this header (a
                 * flag count past the framemap's transforms: osrs236/237
                 * archives 7324-7330 and 14225-14227 against framemap 577);
                 * the new one rejects the frame. */
                struct RSCache_Dat2Frame* n =
                    RSCache_Dat2FrameNewDecodeProfile(&p, f, fm, (char*)bb.exact, size);
                RSCACHE_CHECK(n == NULL);
                RSCache_Dat2FrameFree(n);
                c.frames_f1++;
                bytes_free(&bb);
                continue;
            }
            struct RSCache_Dat2Frame* o =
                Old_Dat2FrameNewDecodeProfile(&po, f, fm, (char*)bb.slack, size);
            struct RSCache_Dat2Frame* n =
                RSCache_Dat2FrameNewDecodeProfile(&p, f, fm, (char*)bb.exact, size);
            if( !o && n && n->trailing_size > 0 )
            {
                /* EXEMPTION (F5): see frame_f5_old. */
                o = frame_f5_old(&bb, fi, fm, n);
                c.frames_f5++;
            }
            bool eq = frame_eq(o, n);
            if( n && n->trailing_size > 0 )
            {
                uint32_t nb = RSCache_Dat2FrameEncodeBoundProfile(&p, n);
                uint32_t nn = nb <= sizeof(b) ? RSCache_Dat2FrameEncodeProfile(&p, n, fm, b, nb) : 0;
                if( nn == (uint32_t)size && memcmp(b, data, nn) == 0 )
                    c.frames_exact++;
            }
            else if( n )
            {
                uint32_t nb = RSCache_Dat2FrameEncodeBoundProfile(&p, n);
                if( nb <= sizeof(a) && !frame_encode_aborts(n, fi, fm) )
                {
                    uint32_t on = Old_Dat2FrameEncodeCodec(
                        n, Old_Dat2FrameCodecVersion(&po), fm, a, nb);
                    uint32_t nn = RSCache_Dat2FrameEncodeProfile(&p, n, fm, b, nb);
                    eq = eq && on == nn && memcmp(a, b, nn) == 0;
                    if( nn == (uint32_t)size && memcmp(b, data, nn) == 0 )
                        c.frames_exact++;
                }
            }
            else
                c.frames_null++;
            if( eq )
                c.frames_eq++;
            Old_Dat2FrameFree(o);
            RSCache_Dat2FrameFree(n);
            bytes_free(&bb);
        }
        RSCache_FileListFree(fl);
        RSCache_Dat2DiskArchiveFree(ar);
    }

    /* Animaya. */
    rt = maya_table >= 0 ? RSCache_Dat2DiskReferenceTable(disk, maya_table) : NULL;
    for( int i = 0; rt && i < rt->id_count; i++ )
    {
        int arch = rt->ids[i];
        struct RSCache_Dat2DiskArchive* ar = RSCache_Dat2DiskArchiveNewLoad(disk, maya_table, arch);
        if( !ar )
            continue;
        if( !RSCache_Dat2DiskArchiveInitMetadata(disk, ar) )
        {
            RSCache_Dat2DiskArchiveFree(ar);
            continue;
        }
        struct RSCache_FileList* fl =
            RSCache_FileListNewFromDecode(ar->data, ar->data_size, ar->file_count);
        for( int f = 0; fl && f < fl->file_count; f++ )
        {
            if( fl->file_sizes[f] <= 0 )
                continue;
            c.animayas++;
            int fid = ar->file_ids ? ar->file_ids[f] : f;
            struct RSCache_Dat2AnimMaya* m =
                RSCache_Dat2AnimMayaNewDecode((arch << 16) | fid, fl->files[f], fl->file_sizes[f]);
            if( m )
                c.animayas_ok++;
            RSCache_Dat2AnimMayaFree(m);
        }
        RSCache_FileListFree(fl);
        RSCache_Dat2DiskArchiveFree(ar);
    }

    printf("  %s: framemaps %d (old==new %d, re-encode exact %d); skeletal tails %d (decoded "
           "%d)\n",
           profile_name, c.framemaps, c.framemaps_eq, c.framemaps_exact, c.skeletal, c.skeletal_ok);
    printf("  %s: frames %d (old==new %d, decoded %d, re-encode exact %d, no framemap %d, "
           "F1 header rejected %d, F5 trailing kept %d); animaya %d (decoded %d)\n",
           profile_name, c.frames, c.frames_eq,
           c.frames - c.frames_null - c.frames_no_map - c.frames_f1, c.frames_exact,
           c.frames_no_map, c.frames_f1, c.frames_f5, c.animayas, c.animayas_ok);
    RSCACHE_CHECK_EQ(c.framemaps_eq, c.framemaps);
    RSCACHE_CHECK_EQ(c.frames_eq, c.frames - c.frames_no_map - c.frames_f1);

    for( int i = 0; i < FM_CACHE; i++ )
        RSCache_Dat2FramemapFree(fms[i]);
    free(fms);
    RSCache_Dat2DiskFree(disk);
}

static void
test_corpus(const char* root)
{
    RSCACHE_TEST_GROUP("(e) every frame / framemap / animaya / skeletal base of real caches");
    /* osrs236/237 carry the frames whose headers the old decoder asserted
     * on (F1). */
    /* Every OldSchool layout the tables name, where the corpus has a cache
     * (tools/fetch_cache_osrs*.sh; cache.osrs184 is the real Jagex 184). */
    static const char* const names[] = {
        "osrs184", "osrs222", "osrs223", "osrs224", "osrs225", "osrs226", "osrs227", "osrs228", "osrs229", "osrs230", "osrs231", "osrs232", "osrs233", "osrs234", "osrs235", "osrs236",
        "osrs237", "osrs238", "osrs239", "osrs240", "osrs241", "osrs242", "osrs243",
    };
    for( int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++ )
    {
        char dir[1024];
        snprintf(dir, sizeof(dir), "%s/cache.%s", root, names[i]);
        corpus_one(dir, names[i]);
    }
}

int
main(int argc, char** argv)
{
    printf("anim forms differential test\n");
    test_pins();
    test_framemaps();
    test_frames();
    test_profiles();
    /* The real caches: the root holding the cache.osrs<N> corpus (default ../..,
     * the repository root when run from 3rd/rscache). Missing ones are skipped. */
    test_corpus(argc > 1 ? argv[1] : "../..");
    return rscache_test_report("anim-forms");
}

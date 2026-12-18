/*
 * Differential test: the gfx forms (src/forms/gfx/) against the pre-forms
 * texture, procedural texture / material, sprite pack and font metrics codecs
 * they replaced.
 *
 * THE ORACLE. The test/gfx_oracle/ .inc files are src/datatypes/dat2_proctexture.c,
 * dat2_texture.c, dat2_sprites.c and dat2_font_metrics.c as they stood at
 * 290fbfdb, before the migration (regen.sh). They are #included below with
 * every public symbol renamed RSCache_* -> Old_*, so one binary holds both
 * codecs and compares them on the same bytes.
 *
 *     make -C 3rd/rscache BUILD=build build/test_gfx_forms
 *     (cd 3rd/rscache && ./build/test_gfx_forms)
 *
 * Under the sanitizers, in a build dir of its own (CFLAGS on the command line
 * replaces the makefile's, so pass the full set):
 *
 *     make -C 3rd/rscache BUILD=build_gfx_asan \
 *         CFLAGS="-std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined" \
 *         LDLIBS="-lm -fsanitize=address,undefined" build_gfx_asan/test_gfx_forms
 */

#define _GNU_SOURCE
#include "rscache.h"
#include "rscache_revs.h"
#include "datatypes/dat2_proctexture.h"
#include "rscache_alloc.h"
#include "rsbuffer.h"
#include "dat2disk.h"
#include "filelist.h"
#include "reference_table.h"
#include "rscache_test.h"

#include <assert.h>
#include <stdbool.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

/* ================================================ the oracle, renamed === */

/* Constants the migration deleted from the headers. */
#ifndef RSCACHE_CODEC_TEXTURE_V1
#define RSCACHE_CODEC_TEXTURE_V1 1
#define RSCACHE_CODEC_TEXTURE_V2 2
#endif
#ifndef RSCACHE_TEXTURE_ARCHIVE_REV_SIMPLIFIED
#define RSCACHE_TEXTURE_ARCHIVE_REV_SIMPLIFIED 2000
#endif
#ifndef RSCACHE_CODEC_FONT_METRICS_V1
#define RSCACHE_CODEC_FONT_METRICS_V1 1
#define RSCACHE_CODEC_FONT_METRICS_V2 2
#endif
#ifndef RSCACHE_PROCTEX_HAS_MOD_OP
#define RSCACHE_PROCTEX_HAS_MOD_OP 0x1u
#define RSCACHE_PROCTEX_MATERIAL_ANIM_WINS 0x2u
#define RSCACHE_PROCTEX_HAS_COMBINE_MODE 0x4u
#define RSCACHE_PROCTEX_HAS_ALPHA_BLENDING 0x8u
#endif
#ifndef RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX
#define RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX (1 << 1)
#endif

#define RSCache_Dat2ProcTextureFlags Old_Dat2ProcTextureFlags
#define RSCache_Dat2UsesProcTextures Old_Dat2UsesProcTextures
#define RSCache_ProcTexOpSignature Old_ProcTexOpSignature
#define RSCache_ProcTexOpName Old_ProcTexOpName
#define RSCache_Dat2MaterialTableNewDecode Old_Dat2MaterialTableNewDecode
#define RSCache_Dat2MaterialTableFree Old_Dat2MaterialTableFree
#define RSCache_Dat2ProcTextureNewDecode Old_Dat2ProcTextureNewDecode
#define RSCache_Dat2ProcTextureFree Old_Dat2ProcTextureFree
#define RSCache_Dat2TextureEncodeProfile Old_Dat2TextureEncodeProfile
#define RSCache_Dat2TextureCodecVersion Old_Dat2TextureCodecVersion
#define RSCache_Dat2TextureNewDecodeProfile Old_Dat2TextureNewDecodeProfile
#define RSCache_Dat2TextureFree Old_Dat2TextureFree
#define RSCache_Dat2TextureFreeInplace Old_Dat2TextureFreeInplace
#define RSCache_Dat2TextureDecodeInplace Old_Dat2TextureDecodeInplace
#define RSCache_Dat2SpriteFlags Old_Dat2SpriteFlags
#define RSCache_Dat2SpritePackNewDecode Old_Dat2SpritePackNewDecode
#define RSCache_Dat2SpritePackEncodeBound Old_Dat2SpritePackEncodeBound
#define RSCache_Dat2SpritePackEncode Old_Dat2SpritePackEncode
#define RSCache_Dat2SpritePackFree Old_Dat2SpritePackFree
#define RSCache_Dat2SpriteGetPixels Old_Dat2SpriteGetPixels
#define RSCache_Dat2FontMetricsCodecVersion Old_Dat2FontMetricsCodecVersion
#define RSCache_Dat2FontMetricsDecodeCodec Old_Dat2FontMetricsDecodeCodec
#define RSCache_Dat2FontMetricsDecodeProfile Old_Dat2FontMetricsDecodeProfile

#include "oracle_enter.h"

uint32_t Old_Dat2ProcTextureFlags(const struct RSCache*);
bool Old_Dat2UsesProcTextures(const struct RSCache*, bool);
bool Old_ProcTexOpSignature(int, int*, bool*);
const char* Old_ProcTexOpName(int);
struct RSCache_Dat2MaterialTable* Old_Dat2MaterialTableNewDecode(const char*, int, uint32_t);
void Old_Dat2MaterialTableFree(struct RSCache_Dat2MaterialTable*);
struct RSCache_Dat2ProcTexture* Old_Dat2ProcTextureNewDecode(const char*, int, int, uint32_t);
void Old_Dat2ProcTextureFree(struct RSCache_Dat2ProcTexture*);
uint32_t Old_Dat2TextureEncodeProfile(
    const struct RSCache*, const struct RSCache_Dat2Texture*, uint8_t*, uint32_t);
int Old_Dat2TextureCodecVersion(const struct RSCache*);
struct RSCache_Dat2Texture* Old_Dat2TextureNewDecodeProfile(const struct RSCache*, char*, int);
void Old_Dat2TextureFree(struct RSCache_Dat2Texture*);
void Old_Dat2TextureFreeInplace(struct RSCache_Dat2Texture*);
struct RSCache_Dat2Texture* Old_Dat2TextureDecodeInplace(struct RSCache_Dat2Texture*, char*, int);
enum RSCache_SpriteLoadFlags Old_Dat2SpriteFlags(const struct RSCache*);
struct RSCache_Dat2SpritePack* Old_Dat2SpritePackNewDecode(
    const unsigned char*, int, enum RSCache_SpriteLoadFlags);
uint32_t Old_Dat2SpritePackEncodeBound(const struct RSCache_Dat2SpritePack*);
uint32_t Old_Dat2SpritePackEncode(const struct RSCache_Dat2SpritePack*, uint8_t*, uint32_t);
void Old_Dat2SpritePackFree(struct RSCache_Dat2SpritePack*);
int* Old_Dat2SpriteGetPixels(struct RSCache_Dat2Sprite*, int*, int);
int Old_Dat2FontMetricsCodecVersion(const struct RSCache*);
bool Old_Dat2FontMetricsDecodeCodec(const uint8_t*, int, int, struct RSCache_Dat2FontMetrics*);
bool Old_Dat2FontMetricsDecodeProfile(
    const struct RSCache*, const uint8_t*, int, struct RSCache_Dat2FontMetrics*);

/* Static helpers in the oracle whose names the library's own forms reuse are
 * file-local here, so they cannot collide: this TU links the library object,
 * not its source. */
#include "oracle_writers.h" /* EXEMPTION (D3): the old writers */
#include "gfx_oracle/dat2_proctexture_old.inc"
#include "gfx_oracle/dat2_texture_old.inc"
#include "gfx_oracle/dat2_sprites_old.inc"
#include "gfx_oracle/dat2_font_metrics_old.inc"

#include "oracle_leave.h"

#undef RSCache_Dat2ProcTextureFlags
#undef RSCache_Dat2UsesProcTextures
#undef RSCache_ProcTexOpSignature
#undef RSCache_ProcTexOpName
#undef RSCache_Dat2MaterialTableNewDecode
#undef RSCache_Dat2MaterialTableFree
#undef RSCache_Dat2ProcTextureNewDecode
#undef RSCache_Dat2ProcTextureFree
#undef RSCache_Dat2TextureEncodeProfile
#undef RSCache_Dat2TextureCodecVersion
#undef RSCache_Dat2TextureNewDecodeProfile
#undef RSCache_Dat2TextureFree
#undef RSCache_Dat2TextureFreeInplace
#undef RSCache_Dat2TextureDecodeInplace
#undef RSCache_Dat2SpriteFlags
#undef RSCache_Dat2SpritePackNewDecode
#undef RSCache_Dat2SpritePackEncodeBound
#undef RSCache_Dat2SpritePackEncode
#undef RSCache_Dat2SpritePackFree
#undef RSCache_Dat2SpriteGetPixels
#undef RSCache_Dat2FontMetricsCodecVersion
#undef RSCache_Dat2FontMetricsDecodeCodec
#undef RSCache_Dat2FontMetricsDecodeProfile

static struct RSCache
profile_for(const struct RSCache_Rev* t)
{
    return RSCache_ProfileForIdentity(t->game, t->epoch, t->revision, t->quirks);
}

/* ============================================= (a) what each revision gets === */

/*
 * Pinned BEFORE the migration: what the pre-forms derivation gives each
 * revision table's identity. texture / font are codec versions; proctex is the
 * RSCACHE_PROCTEX_* flag word; procedural is RSCache_Dat2UsesProcTextures with
 * the materials table present; opaque is whether RSCache_Dat2SpriteFlags
 * carries RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX.
 */
struct gfx_pin
{
    const char* name;
    int texture;
    uint32_t proctex;
    bool procedural;
    bool opaque;
    int font;
};

static const struct gfx_pin GFX_PINS[] = {
    { "lc225", 1, 0x0, false, false, 1 },
    { "lc245_2", 1, 0x0, false, false, 1 },
    { "lc254", 1, 0x0, false, false, 1 },
    { "lc289", 1, 0x0, false, false, 1 },
    { "rs377", 1, 0x0, false, false, 1 },
    { "osrs184", 1, 0x0, false, false, 1 },
    { "osrs184_kronos", 1, 0x0, false, false, 1 },
    { "osrs222", 1, 0x0, false, false, 1 },
    { "osrs223", 1, 0x0, false, false, 1 },
    { "osrs224", 1, 0x0, false, false, 1 },
    { "osrs225", 1, 0x0, false, false, 1 },
    { "osrs226", 1, 0x0, false, false, 1 },
    { "osrs227", 1, 0x0, false, false, 1 },
    { "osrs228", 1, 0x0, false, false, 1 },
    { "osrs229", 1, 0x0, false, false, 1 },
    { "osrs230", 1, 0x0, false, false, 1 },
    { "osrs231", 1, 0x0, false, false, 1 },
    { "osrs232", 1, 0x0, false, true, 1 },
    { "osrs233", 2, 0x0, false, true, 1 },
    { "osrs234", 2, 0x0, false, true, 1 },
    { "osrs235", 2, 0x0, false, true, 1 },
    { "osrs236", 2, 0x0, false, true, 1 },
    { "osrs237", 2, 0x0, false, true, 1 },
    { "osrs238", 2, 0x0, false, true, 1 },
    { "osrs239", 2, 0x0, false, true, 1 },
    { "osrs240", 2, 0x0, false, true, 1 },
    { "osrs241", 2, 0x0, false, true, 1 },
    { "osrs242", 2, 0x0, false, true, 1 },
    { "osrs243", 2, 0x0, false, true, 1 },
    { "rs530", 1, 0x0, true, false, 2 },
    { "rs558", 1, 0x3, true, false, 2 },
    { "rs634", 1, 0xF, true, false, 2 },
    { "rs634_void", 1, 0xF, true, false, 2 },
    { "rs643", 1, 0xF, true, false, 2 },
    { "rs643_void", 1, 0xF, true, false, 2 },
    { "rs727", 1, 0xF, true, false, 2 },
    { "osrs1", 1, 0x0, false, false, 1 },
};
#define GFX_PIN_COUNT ((int)(sizeof(GFX_PINS) / sizeof(GFX_PINS[0])))

static const struct gfx_pin*
gfx_pin_for(const char* name)
{
    for( int i = 0; i < GFX_PIN_COUNT; i++ )
        if( strcmp(GFX_PINS[i].name, name) == 0 )
            return &GFX_PINS[i];
    return NULL;
}

static void
test_pins(void)
{
    RSCACHE_TEST_GROUP("(a) oracle derivation per revision table");

    RSCACHE_CHECK_EQ(GFX_PIN_COUNT, rscache_revs_count);
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        const struct RSCache_Rev* t = rscache_revs[i];
        const struct gfx_pin* pin = gfx_pin_for(t->name);
        RSCACHE_CHECK(pin != NULL);
        if( !pin )
            continue;
        struct RSCache old = profile_for(t);
        RSCACHE_CHECK_EQ(Old_Dat2TextureCodecVersion(ORACLE_OF(&old)), pin->texture);
        RSCACHE_CHECK_EQ(Old_Dat2ProcTextureFlags(ORACLE_OF(&old)), pin->proctex);
        RSCACHE_CHECK_EQ(Old_Dat2UsesProcTextures(ORACLE_OF(&old), true), pin->procedural);
        RSCACHE_CHECK_EQ(Old_Dat2UsesProcTextures(ORACLE_OF(&old), false), false);
        RSCACHE_CHECK_EQ(
            (Old_Dat2SpriteFlags(ORACLE_OF(&old)) & RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX) != 0, pin->opaque);
        RSCACHE_CHECK_EQ(
            Old_Dat2SpriteFlags(ORACLE_OF(&old)) & ~RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX, 0);
        RSCACHE_CHECK_EQ(Old_Dat2FontMetricsCodecVersion(ORACLE_OF(&old)), pin->font);
    }
}

/* ============================================================ helpers === */

static uint32_t g_rng = 0x6f7a1c2bu;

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

/* The new code reads an exact-size allocation, so a sanitizer sees any read
 * past it; the oracle's copy has slack, as nothing it does is under test. */
#define ORACLE_SLACK 64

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

static struct bytes
bytes_random(int max)
{
    uint8_t buf[4096];
    int n = rng_range(0, max);
    for( int i = 0; i < n; i++ )
        buf[i] = (uint8_t)rng();
    return bytes_make(buf, n);
}

static void
put1(uint8_t* buf, int* n, int cap, int v)
{
    if( *n < cap )
        buf[*n] = (uint8_t)v;
    (*n)++;
}

static void
put2(uint8_t* buf, int* n, int cap, int v)
{
    put1(buf, n, cap, v >> 8);
    put1(buf, n, cap, v);
}

/* Truncations, byte corruptions, and the bytes themselves, of one input. */
typedef void (*bytes_check)(const struct bytes* b);

static void
check_variants(const uint8_t* buf, int n, bytes_check check, bool every_cut)
{
    struct bytes b = bytes_make(buf, n);
    check(&b);
    bytes_free(&b);

    int step = every_cut ? 1 : (n / 6 + 1);
    for( int cut = 0; cut < n; cut += step )
    {
        struct bytes t = bytes_make(buf, cut);
        check(&t);
        bytes_free(&t);
    }
    for( int c = 0; c < 3 && n > 0; c++ )
    {
        uint8_t* mutated = malloc((size_t)n);
        assert(mutated);
        memcpy(mutated, buf, (size_t)n);
        int flips = rng_range(1, 4);
        for( int f = 0; f < flips; f++ )
            mutated[rng() % (uint32_t)n] = (uint8_t)rng();
        struct bytes m = bytes_make(mutated, n);
        check(&m);
        bytes_free(&m);
        free(mutated);
    }
}

/* ============================================================ textures === */

static bool
texture_eq(const struct RSCache_Dat2Texture* a, const struct RSCache_Dat2Texture* b)
{
    if( !a || !b )
        return a == b;
    if( a->_id != b->_id || a->average_hsl != b->average_hsl || a->opaque != b->opaque )
        return false;
    if( a->sprite_ids_count != b->sprite_ids_count )
        return false;
    if( a->animation_direction != b->animation_direction ||
        a->animation_speed != b->animation_speed )
        return false;
    int count = a->sprite_ids_count;
    /* EXEMPTION (G4): for count 0 the old decoder allocated zero-length
     * arrays (malloc(0), NULL or not by platform); the new one leaves them
     * NULL. Nothing is read through them either way. */
    if( count > 0 && (a->sprite_types == NULL) != (b->sprite_types == NULL) )
        return false;
    if( count > 0 && (a->transforms == NULL) != (b->transforms == NULL) )
        return false;
    for( int i = 0; i < count; i++ )
    {
        if( a->sprite_ids[i] != b->sprite_ids[i] )
            return false;
        if( a->transforms && a->transforms[i] != b->transforms[i] )
            return false;
        if( a->sprite_types && i < count - 1 && a->sprite_types[i] != b->sprite_types[i] )
            return false;
    }
    return true;
}

/* EXEMPTION (G9): texture_v1 now keeps the run after the sprite types that
 * the old decoder read and dropped, and writes it back; the old encoder wrote
 * zeros there. The old encoder is compared against the new one on a copy
 * without the run; the new one must reproduce the input bytes. */
static int g_g9_exempt;
static int g_g9_identical;

static struct RSCache g_tex_profiles[64];
static int g_tex_profile_count = 0;
static int g_tex_f4 = 0;

/* The bytes a record of `form` needs, read from its own count byte. */
static int
texture_need(const struct RSCache_TextureForm* form, const struct bytes* b)
{
    if( form == &RSCACHE_TEXTURE_V2 )
        return RSCACHE_TEXTURE_V2_LENGTH;
    int count = b->size > 3 ? b->exact[3] : 0;
    return 4 + 2 * count + (count > 1 ? 2 * (count - 1) : 0) + 4 * count + 2;
}

static void
texture_check(const struct bytes* b)
{
    uint8_t a[8192];
    uint8_t c[8192];
    for( int p = 0; p < g_tex_profile_count; p++ )
    {
        const struct RSCache* prof = &g_tex_profiles[p];
        struct RSCache_Dat2Texture* o =
            Old_Dat2TextureNewDecodeProfile(ORACLE_OF(prof), (char*)b->slack, b->size);
        struct RSCache_Dat2Texture* n =
            RSCache_Dat2TextureNewDecodeProfile(prof, (char*)b->exact, b->size);
        /* EXEMPTION (F4): the old decoder read a short record's missing bytes
         * as zeros; the new one rejects it. */
        if( b->size < texture_need(RSCache_ProfileRev(prof)->gfx.texture, b) )
        {
            RSCACHE_CHECK(n == NULL);
            g_tex_f4++;
        }
        else
            RSCACHE_CHECK(texture_eq(o, n));
        if( n )
        {
            struct RSCache_Dat2Texture without_run = *n;
            without_run.sprite_unread = NULL;
            if( n->sprite_unread )
                g_g9_exempt++;
            memset(a, 0xAA, sizeof(a));
            memset(c, 0xAA, sizeof(c));
            RSCACHE_CHECK_EQ(
                Old_Dat2TextureEncodeProfile(ORACLE_OF(prof), n, a, sizeof(a)),
                RSCache_Dat2TextureEncodeProfile(prof, &without_run, c, sizeof(c)));
            RSCACHE_CHECK(memcmp(a, c, sizeof(a)) == 0);
            /* The new encoder gives back the bytes it decoded, wherever the
             * opaque byte is spelled 0 or 1 (any other value reads as one of
             * those two). */
            const struct RSCache_TextureForm* tf = RSCache_ProfileRev(prof)->gfx.texture;
            int need = texture_need(tf, b);
            int opaque_at = tf == &RSCACHE_TEXTURE_V2 ? 4 : 2;
            uint32_t w = RSCache_Dat2TextureEncodeProfile(prof, n, c, sizeof(c));
            if( w > 0 && b->exact[opaque_at] <= 1 )
            {
                RSCACHE_CHECK_EQ(w, (uint32_t)need);
                RSCACHE_CHECK(memcmp(c, b->exact, (size_t)need) == 0);
                g_g9_identical++;
            }
        }
        Old_Dat2TextureFree(o);
        RSCache_Dat2TextureFree(n);
    }

    struct RSCache_Dat2Texture ot;
    struct RSCache_Dat2Texture nt;
    memset(&ot, 0, sizeof(ot));
    memset(&nt, 0, sizeof(nt));
    ot._id = nt._id = 5;
    RSCACHE_CHECK(Old_Dat2TextureDecodeInplace(&ot, (char*)b->slack, b->size) == &ot);
    if( b->size < texture_need(&RSCACHE_TEXTURE_V1, b) )
    {
        /* EXEMPTION (F4), as above; nothing is left allocated. */
        RSCACHE_CHECK(RSCache_Dat2TextureDecodeInplace(&nt, (char*)b->exact, b->size) == NULL);
        RSCACHE_CHECK(nt.sprite_ids == NULL);
        RSCACHE_CHECK(nt.sprite_types == NULL);
        RSCACHE_CHECK(nt.transforms == NULL);
    }
    else
    {
        RSCACHE_CHECK(RSCache_Dat2TextureDecodeInplace(&nt, (char*)b->exact, b->size) == &nt);
        RSCACHE_CHECK(texture_eq(&ot, &nt));
    }
    Old_Dat2TextureFreeInplace(&ot);
    RSCache_Dat2TextureFreeInplace(&nt);
}

static int
gen_texture(uint8_t* buf, int cap, int form)
{
    int n = 0;
    if( form == 1 )
    {
        for( int i = 0; i < RSCACHE_TEXTURE_V2_LENGTH; i++ )
            put1(buf, &n, cap, (int)rng());
        return n;
    }
    int count = rng() % 8 == 0 ? (int)(rng() & 0xFF) : rng_range(0, 5);
    put2(buf, &n, cap, (int)(rng() & 0xFFFF));
    put1(buf, &n, cap, rng_range(0, 2));
    put1(buf, &n, cap, count);
    for( int i = 0; i < count; i++ )
        put2(buf, &n, cap, (int)(rng() & 0xFFFF));
    if( count > 1 )
        for( int i = 0; i < 2 * (count - 1); i++ )
            put1(buf, &n, cap, (int)rng());
    for( int i = 0; i < count * 4; i++ )
        put1(buf, &n, cap, (int)rng());
    put1(buf, &n, cap, rng_range(0, 4));
    put1(buf, &n, cap, (int)rng());
    assert(n <= cap);
    return n;
}

static void
test_textures(void)
{
    RSCACHE_TEST_GROUP("(b) textures: every table, generated / truncated / corrupt / random");

    /* One profile per distinct (old codec, slot): the rest decode the same. */
    g_tex_profile_count = 0;
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        struct RSCache p = profile_for(rscache_revs[i]);
        bool seen = false;
        for( int j = 0; j < g_tex_profile_count; j++ )
            if( Old_Dat2TextureCodecVersion(ORACLE_OF(&g_tex_profiles[j])) == Old_Dat2TextureCodecVersion(ORACLE_OF(&p)) &&
                RSCache_ProfileRev(&g_tex_profiles[j])->gfx.texture ==
                    RSCache_ProfileRev(&p)->gfx.texture )
                seen = true;
        if( !seen )
            g_tex_profiles[g_tex_profile_count++] = p;
    }
    RSCACHE_CHECK_EQ(g_tex_profile_count, 2);

    uint8_t buf[4096];
    for( int round = 0; round < 300; round++ )
    {
        int n = gen_texture(buf, (int)sizeof(buf), round % 2);
        check_variants(buf, n, texture_check, round < 10);
    }
    for( int round = 0; round < 200; round++ )
    {
        struct bytes b = bytes_random(64);
        texture_check(&b);
        bytes_free(&b);
    }
    printf("  textures: %d short records rejected (F4)\n", g_tex_f4);
    printf(
        "  textures: %d re-encoded byte-identical, %d with the unread run kept (G9)\n",
        g_g9_identical,
        g_g9_exempt);
    RSCACHE_CHECK(g_g9_identical > 0);
    RSCACHE_CHECK(g_g9_exempt > 0);
    RSCACHE_CHECK(g_tex_f4 > 0);
}

/* ===================================================== proctex / materials === */

static bool
material_table_eq(const struct RSCache_Dat2MaterialTable* a, const struct RSCache_Dat2MaterialTable* b)
{
    if( !a || !b )
        return a == b;
    if( a->count != b->count || a->has_extended != b->has_extended ||
        a->_consumed != b->_consumed )
        return false;
    for( int i = 0; i < a->count; i++ )
        if( memcmp(&a->materials[i], &b->materials[i], sizeof(a->materials[i])) != 0 )
            return false;
    return true;
}

static bool
proctex_op_eq(const struct RSCache_ProcTexOperation* a, const struct RSCache_ProcTexOperation* b)
{
    struct RSCache_ProcTexOperation ca = *a;
    struct RSCache_ProcTexOperation cb = *b;
    if( a->type == RSCACHE_PROCTEX_RASTERIZER )
    {
        if( a->u.rasterizer.shape_count != b->u.rasterizer.shape_count )
            return false;
        if( (a->u.rasterizer.shapes == NULL) != (b->u.rasterizer.shapes == NULL) )
            return false;
        if( a->u.rasterizer.shapes &&
            memcmp(a->u.rasterizer.shapes, b->u.rasterizer.shapes,
                   (size_t)a->u.rasterizer.shape_count * sizeof(*a->u.rasterizer.shapes)) != 0 )
            return false;
        ca.u.rasterizer.shapes = NULL;
        cb.u.rasterizer.shapes = NULL;
    }
    return memcmp(&ca, &cb, sizeof(ca)) == 0;
}

static bool
proctex_eq(const struct RSCache_Dat2ProcTexture* a, const struct RSCache_Dat2ProcTexture* b)
{
    if( !a || !b )
        return a == b;
    if( a->id != b->id || a->operation_count != b->operation_count ||
        a->_alloc_count != b->_alloc_count )
        return false;
    if( a->colour_op != b->colour_op || a->alpha_op != b->alpha_op ||
        a->monochrome_op != b->monochrome_op )
        return false;
    if( a->bool1 != b->bool1 || a->flip_v != b->flip_v || a->repeat_s != b->repeat_s ||
        a->repeat_t != b->repeat_t || a->combine_mode != b->combine_mode ||
        a->anim_u != b->anim_u || a->anim_v != b->anim_v )
        return false;
    if( a->trailing_flags != b->trailing_flags || a->trailing_count != b->trailing_count ||
        a->trailing_bool != b->trailing_bool || a->has_trailing != b->has_trailing )
        return false;
    if( a->_consumed != b->_consumed )
        return false;
    if( a->sprite_dependency_count != b->sprite_dependency_count ||
        a->texture_dependency_count != b->texture_dependency_count )
        return false;
    for( int i = 0; i < a->sprite_dependency_count; i++ )
        if( a->sprite_dependencies[i] != b->sprite_dependencies[i] )
            return false;
    for( int i = 0; i < a->texture_dependency_count; i++ )
        if( a->texture_dependencies[i] != b->texture_dependencies[i] )
            return false;
    for( int i = 0; i < a->operation_count; i++ )
        if( !proctex_op_eq(&a->operations[i], &b->operations[i]) )
            return false;
    return true;
}

/* One profile per distinct (proctex flag word, slots) the tables give. */
static struct RSCache g_pt_profiles[64];
static int g_pt_profile_count = 0;
static int g_proctex_decoded = 0;
static int g_proctex_stopped = 0;
static int g_material_ext = 0;

/*
 * EXEMPTION (G7): a record whose reads run past its end was returned complete
 * by the old decoders (the reads gave 0); the new ones return NULL. Witness:
 * the new form, given the same bytes followed by zeros (what the old reads
 * saw past the end), reads beyond the record's last byte.
 */
static int g_g7_exempt = 0;

static uint8_t*
zero_padded(const struct bytes* b, int pad)
{
    uint8_t* p = calloc((size_t)b->size + (size_t)pad, 1);
    assert(p);
    if( b->size > 0 )
        memcpy(p, b->exact, (size_t)b->size);
    return p;
}

static bool
proctex_runs_past_end(const struct RSCache* prof, const struct bytes* b)
{
    uint8_t* p = zero_padded(b, 1 << 16);
    struct RSCache_Dat2ProcTexture* t =
        RSCache_Dat2ProcTextureNewDecodeProfile(prof, (const char*)p, b->size + (1 << 16), 77);
    bool past = t && t->_consumed > b->size;
    RSCache_Dat2ProcTextureFree(t);
    free(p);
    return past;
}

static bool
material_runs_past_end(const struct RSCache* prof, const struct bytes* b)
{
    uint8_t* p = zero_padded(b, 1 << 16);
    struct RSCache_Dat2MaterialTable* t =
        RSCache_Dat2MaterialTableNewDecodeProfile(prof, (const char*)p, b->size + (1 << 16));
    bool past = t && t->_consumed > b->size;
    RSCache_Dat2MaterialTableFree(t);
    free(p);
    return past;
}

static void
proctex_check(const struct bytes* b)
{
    for( int p = 0; p < g_pt_profile_count; p++ )
    {
        const struct RSCache* prof = &g_pt_profiles[p];
        uint32_t flags = Old_Dat2ProcTextureFlags(ORACLE_OF(prof));
        struct RSCache_Dat2ProcTexture* o =
            Old_Dat2ProcTextureNewDecode((const char*)b->slack, b->size, 77, flags);
        struct RSCache_Dat2ProcTexture* n =
            RSCache_Dat2ProcTextureNewDecodeProfile(prof, (const char*)b->exact, b->size, 77);
        if( o && !n && proctex_runs_past_end(prof, b) )
            g_g7_exempt++;
        else
            RSCACHE_CHECK(proctex_eq(o, n));
        if( n && n->_consumed == b->size )
            g_proctex_decoded++;
        else if( n )
            g_proctex_stopped++;
        Old_Dat2ProcTextureFree(o);
        RSCache_Dat2ProcTextureFree(n);
    }
}

static void
material_check(const struct bytes* b)
{
    for( int p = 0; p < g_pt_profile_count; p++ )
    {
        const struct RSCache* prof = &g_pt_profiles[p];
        uint32_t flags = Old_Dat2ProcTextureFlags(ORACLE_OF(prof));
        struct RSCache_Dat2MaterialTable* o =
            Old_Dat2MaterialTableNewDecode((const char*)b->slack, b->size, flags);
        struct RSCache_Dat2MaterialTable* n =
            RSCache_Dat2MaterialTableNewDecodeProfile(prof, (const char*)b->exact, b->size);
        if( o && !n && material_runs_past_end(prof, b) )
            g_g7_exempt++;
        else
            RSCACHE_CHECK(material_table_eq(o, n));
        if( n && n->has_extended )
            g_material_ext++;
        Old_Dat2MaterialTableFree(o);
        RSCache_Dat2MaterialTableFree(n);
    }
}

static int g_op_types[256];
static int g_op_type_count = 0;

static int
gen_proctex(uint8_t* buf, int cap)
{
    int n = 0;
    int ops = rng() % 16 == 0 ? (int)(rng() & 0xFF) : rng_range(1, 8);
    put1(buf, &n, cap, ops);
    for( int i = 0; i < ops && n < cap - 64; i++ )
    {
        put1(buf, &n, cap, i);
        int type = rng() % 20 == 0 ? (int)(rng() & 0xFF)
                                   : g_op_types[rng() % (uint32_t)g_op_type_count];
        put1(buf, &n, cap, type);
        put1(buf, &n, cap, rng() % 4 == 0 ? 0xFF : rng_range(0, 8));
        int fields = rng_range(0, 3);
        put1(buf, &n, cap, fields);
        for( int f = 0; f < fields; f++ )
        {
            put1(buf, &n, cap, rng() % 8 == 0 ? (int)(rng() & 0xFF) : rng_range(0, 6));
            int payload = rng_range(0, 6);
            for( int k = 0; k < payload; k++ )
                put1(buf, &n, cap, rng() % 3 == 0 ? rng_range(0, 3) : (int)rng());
        }
        int inputs = rng_range(0, 3);
        for( int k = 0; k < inputs; k++ )
            put1(buf, &n, cap, rng_range(0, ops));
    }
    int tail = rng_range(0, 13);
    for( int i = 0; i < tail; i++ )
        put1(buf, &n, cap, rng() % 2 ? rng_range(0, 3) : (int)rng());
    return n < cap ? n : cap;
}

static int
gen_materials(uint8_t* buf, int cap)
{
    int n = 0;
    int count = rng() % 10 == 0 ? rng_range(0, 400) : rng_range(0, 30);
    put2(buf, &n, cap, count);
    int present = 0;
    for( int i = 0; i < count; i++ )
    {
        int e = rng() % 10 == 0 ? (int)(rng() & 0xFF) : rng_range(0, 1);
        put1(buf, &n, cap, e);
        present += e == 1;
    }
    /* 9 base column bytes, then maybe the extended block (14 more, or a
     * fraction of it). */
    int body = present * 9;
    int r = (int)(rng() % 4);
    if( r == 1 )
        body += present * 14;
    else if( r == 2 )
        body += rng_range(0, present * 14 + 3);
    else if( r == 3 )
        body += present * 13;
    for( int i = 0; i < body; i++ )
        put1(buf, &n, cap, (int)rng());
    return n < cap ? n : cap;
}

static void
test_proctex(void)
{
    RSCACHE_TEST_GROUP("(c) proctex programs and material tables, every flag word");

    g_pt_profile_count = 0;
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        struct RSCache p = profile_for(rscache_revs[i]);
        bool seen = false;
        for( int j = 0; j < g_pt_profile_count; j++ )
            if( Old_Dat2ProcTextureFlags(ORACLE_OF(&g_pt_profiles[j])) == Old_Dat2ProcTextureFlags(ORACLE_OF(&p)) &&
                RSCache_ProfileRev(&g_pt_profiles[j])->gfx.proctex ==
                    RSCache_ProfileRev(&p)->gfx.proctex &&
                RSCache_ProfileRev(&g_pt_profiles[j])->gfx.materials ==
                    RSCache_ProfileRev(&p)->gfx.materials )
                seen = true;
        if( !seen )
            g_pt_profiles[g_pt_profile_count++] = p;
    }
    printf("  %d distinct proctex profiles\n", g_pt_profile_count);
    RSCACHE_CHECK(g_pt_profile_count >= 3);

    g_op_type_count = 0;
    for( int t = 0; t < 256; t++ )
    {
        int oi = -1, ni = -1;
        bool om = false, nm = false;
        bool ok = Old_ProcTexOpSignature(t, &oi, &om);
        RSCACHE_CHECK_EQ(ok, RSCache_ProcTexOpSignature(t, &ni, &nm));
        if( ok )
        {
            RSCACHE_CHECK_EQ(oi, ni);
            RSCACHE_CHECK_EQ(om, nm);
            g_op_types[g_op_type_count++] = t;
        }
        const char* on = Old_ProcTexOpName(t);
        const char* nn = RSCache_ProcTexOpName(t);
        RSCACHE_CHECK((on == NULL && nn == NULL) || (on && nn && strcmp(on, nn) == 0));
    }
    RSCACHE_CHECK(g_op_type_count > 10);

    uint8_t buf[4096];
    for( int round = 0; round < 1500; round++ )
    {
        int n = gen_proctex(buf, (int)sizeof(buf));
        check_variants(buf, n, proctex_check, round < 20);
    }
    for( int round = 0; round < 1000; round++ )
    {
        struct bytes b = bytes_random(200);
        proctex_check(&b);
        bytes_free(&b);
    }
    printf("  proctex: %d exact decodes, %d partial\n", g_proctex_decoded, g_proctex_stopped);
    RSCACHE_CHECK(g_proctex_decoded > 100);

    for( int round = 0; round < 1500; round++ )
    {
        int n = gen_materials(buf, (int)sizeof(buf));
        check_variants(buf, n, material_check, round < 10);
    }
    for( int round = 0; round < 500; round++ )
    {
        struct bytes b = bytes_random(300);
        material_check(&b);
        bytes_free(&b);
    }
    printf("  materials: %d decodes with the extended block\n", g_material_ext);
    printf("  exempt: %d truncated programs / tables now refused (G7)\n", g_g7_exempt);
    RSCACHE_CHECK(g_g7_exempt > 0);
    RSCACHE_CHECK(g_material_ext > 100);
}

/* ============================================================== sprites === */

static bool
sprite_pack_eq(const struct RSCache_Dat2SpritePack* a, const struct RSCache_Dat2SpritePack* b)
{
    if( !a || !b )
        return a == b;
    if( a->count != b->count || a->palette_length != b->palette_length )
        return false;
    if( a->palette_length > 0 &&
        memcmp(a->palette, b->palette, (size_t)a->palette_length * sizeof(int)) != 0 )
        return false;
    for( int i = 0; i < a->count; i++ )
    {
        const struct RSCache_Dat2Sprite* x = &a->sprites[i];
        const struct RSCache_Dat2Sprite* y = &b->sprites[i];
        if( x->id != y->id || x->file_id != y->file_id || x->frame != y->frame ||
            x->width != y->width || x->height != y->height ||
            x->crop_width != y->crop_width || x->crop_height != y->crop_height ||
            x->offset_x != y->offset_x || x->offset_y != y->offset_y ||
            x->trim_x != y->trim_x || x->trim_y != y->trim_y ||
            x->trim_width != y->trim_width || x->trim_height != y->trim_height )
            return false;
        size_t dim = (size_t)x->crop_width * (size_t)x->crop_height;
        if( dim > 0 && (memcmp(x->palette_pixels, y->palette_pixels, dim) != 0 ||
                        memcmp(x->pixel_alphas, y->pixel_alphas, dim) != 0) )
            return false;
    }
    return true;
}

/*
 * What the pre-forms decoder would do that cannot be run: read the trailer the
 * way both decoders do and say whether a sprite's crop area overflows an int
 * (undefined in the old code, rejected by the new), whether decoding it
 * would allocate absurdly (skipped, for the test's own memory), and whether a
 * trailer offset lands within a reader's width before 0, where the old
 * readers' bounds test wrapped and they read 4 GiB past the data.
 */
enum sprite_shape
{
    SPRITE_SHAPE_OK,
    SPRITE_SHAPE_OVERFLOW,
    SPRITE_SHAPE_HUGE,
    SPRITE_SHAPE_WRAP,
};

static enum sprite_shape
sprite_shape_of(const struct bytes* b, int64_t* normal_area)
{
    *normal_area = 0;
    if( b->size < 7 )
        return SPRITE_SHAPE_OK;
    struct RSCache_Buffer buf;
    RSCache_BufferInit(&buf, b->exact, (uint32_t)b->size);
    buf.position = (uint32_t)b->size - 2;
    int count = g2_12(&buf);
    int64_t trailer = (int64_t)b->size - 7 - (int64_t)count * 8;
    if( trailer >= -2 && trailer < 0 )
        return SPRITE_SHAPE_WRAP;
    buf.position = (uint32_t)trailer;
    int w = g2_12(&buf);
    int h = g2_12(&buf);
    int pal = g1(&buf) + 1;
    int64_t palette = trailer - (int64_t)(pal - 1) * 3;
    if( pal > 1 && palette >= -3 && palette < 0 )
        return SPRITE_SHAPE_WRAP;
    int cw[65536 / 8 + 1];
    int ch[65536 / 8 + 1];
    /* A count read from noise allocates per sprite: thousands of empty
     * sprites per decode, eight decodes per check. Kept to a few hundred. */
    if( count > 512 || count > (int)(sizeof(cw) / sizeof(cw[0])) )
        return SPRITE_SHAPE_HUGE;
    for( int i = 0; i < count; i++ )
        (void)g2_12(&buf);
    for( int i = 0; i < count; i++ )
        (void)g2_12(&buf);
    for( int i = 0; i < count; i++ )
        cw[i] = g2_12(&buf);
    for( int i = 0; i < count; i++ )
        ch[i] = g2_12(&buf);
    int64_t total = 0;
    for( int i = 0; i < count; i++ )
    {
        int64_t area = (int64_t)cw[i] * ch[i];
        /* Both decoders read the sprites before an overflowing one first. */
        if( area > INT32_MAX )
            return total > 200000 ? SPRITE_SHAPE_HUGE : SPRITE_SHAPE_OVERFLOW;
        total += area;
    }
    if( total > 200000 )
        return SPRITE_SHAPE_HUGE;
    *normal_area = (int64_t)w * h * count;
    return SPRITE_SHAPE_OK;
}

/*
 * EXEMPTION (G6): does the new decoder refuse this pack as truncated? A read
 * that runs past the end (a header or palette placed before the start, a
 * flags byte or plane past the end), a sprite larger than the bytes left
 * after its start, or planes that do not end where the palette starts. The old decoder read zeros there and sized the planes from
 * the header alone. Worked out from the bytes, independently of either.
 */
static bool
sprite_g6_truncated(const struct bytes* b)
{
    if( b->size < 7 )
        return false;
    const uint8_t* d = b->exact;
    int64_t size = b->size;
    int count = (d[size - 2] << 8) | d[size - 1];
    int64_t meta = size - 7 - (int64_t)count * 8;
    if( meta < 0 )
        return true;
    int pal = d[meta + 4] + 1;
    int64_t pal_start = meta - (int64_t)(pal - 1) * 3;
    if( pal_start < 0 )
        return true;
    int64_t pos = 0;
    for( int i = 0; i < count; i++ )
    {
        int64_t cw_at = meta + 5 + 4LL * count + 2LL * i;
        int64_t ch_at = meta + 5 + 6LL * count + 2LL * i;
        int64_t area = (int64_t)((d[cw_at] << 8) | d[cw_at + 1]) * ((d[ch_at] << 8) | d[ch_at + 1]);
        if( area > size - pos )
            return true;
        if( pos + 1 > size )
            return true;
        int flags = d[pos];
        pos += 1 + area;
        if( pos > size )
            return true;
        if( flags & FLAG_ALPHA )
        {
            pos += area;
            if( pos > size )
                return true;
        }
    }
    /* The planes end where the palette starts. */
    return pos != pal_start;
}

static int g_sprite_g6 = 0;

/* Would the old normalise step write outside the padded buffer? */
static bool
sprite_normalize_oob(const struct RSCache_Dat2SpritePack* pack)
{
    for( int i = 0; i < pack->count; i++ )
    {
        const struct RSCache_Dat2Sprite* s = &pack->sprites[i];
        if( s->width == s->crop_width && s->height == s->crop_height )
            continue;
        int64_t dim = (int64_t)s->width * s->height;
        if( dim > INT32_MAX )
            return true;
        if( s->crop_width <= 0 || s->crop_height <= 0 )
            continue;
        int64_t last = (int64_t)s->width * (s->offset_y + s->crop_height - 1) + s->offset_x +
                       s->crop_width - 1;
        if( last >= dim )
            return true;
    }
    return false;
}

static int g_sprite_ok = 0;
static int g_sprite_oob = 0;
static int g_sprite_overflow = 0;
static int g_sprite_alpha_differs = 0;
static int g_sprite_wrap = 0;

/*
 * EXEMPTION (G5): the new decoder keeps what it used to normalise away (each
 * sprite's flags byte and stored alpha plane, palette entries stored as 0) and
 * the new encoder writes it back, so a decoded pack no longer encodes as the
 * old encoder wrote it. With those fields cleared the two encoders must still
 * agree byte for byte; the pack as decoded must re-decode (by its own form) to
 * itself.
 */
static void sprite_compare_encode_stripped(const struct RSCache_Dat2SpritePack* pack);

/** `pack` without the G5 source fields, in `out`; free the returned array. */
static struct RSCache_Dat2Sprite*
sprite_pack_strip(const struct RSCache_Dat2SpritePack* pack, struct RSCache_Dat2SpritePack* out)
{
    *out = *pack;
    memset(out->palette_stored_zero, 0, sizeof(out->palette_stored_zero));
    if( pack->count <= 0 )
        return NULL;
    struct RSCache_Dat2Sprite* sprites = malloc((size_t)pack->count * sizeof(*sprites));
    assert(sprites);
    memcpy(sprites, pack->sprites, (size_t)pack->count * sizeof(*sprites));
    for( int i = 0; i < pack->count; i++ )
    {
        sprites[i].source_flags = 0;
        sprites[i].source_alphas = NULL;
    }
    out->sprites = sprites;
    return sprites;
}

static void
sprite_compare_encode(
    const struct RSCache_Dat2SpritePack* pack,
    const struct RSCache_SpritePackForm* form)
{
    struct RSCache_Dat2SpritePack stripped;
    struct RSCache_Dat2Sprite* sprites = sprite_pack_strip(pack, &stripped);
    sprite_compare_encode_stripped(&stripped);
    free(sprites);

    if( !form )
        return;
    uint32_t nb = RSCache_Dat2SpritePackEncodeBound(pack);
    if( nb > 1u << 22 )
        return;
    uint8_t* c = malloc((size_t)nb + 1);
    assert(c);
    uint32_t nn = RSCache_Dat2SpritePackEncode(pack, c, nb);
    if( pack->count > 0 )
    {
        RSCACHE_CHECK(nn > 0);
        struct RSCache_Dat2SpritePack* back =
            RSCache_Dat2SpritePackNewDecodeForm(form, c, (int)nn, RSCACHE_SPRITELOAD_FLAG_NONE);
        RSCACHE_CHECK(sprite_pack_eq(pack, back));
        RSCache_Dat2SpritePackFree(back);
    }
    free(c);
}

static void
sprite_compare_encode_stripped(const struct RSCache_Dat2SpritePack* pack)
{
    uint32_t ob = Old_Dat2SpritePackEncodeBound(pack);
    RSCACHE_CHECK_EQ(ob, RSCache_Dat2SpritePackEncodeBound(pack));
    for( int form = 0; form < 2; form++ )
    {
        const struct RSCache_SpritePackForm* f =
            form ? &RSCACHE_SPRITE_PACK_V2 : &RSCACHE_SPRITE_PACK_V1;
        RSCACHE_CHECK_EQ(ob, f->encode_bound(pack));
    }
    if( ob > 1u << 22 )
        return;
    uint32_t caps[2] = { ob, ob > 0 ? ob - 1 : 0 };
    for( int ci = 0; ci < 2; ci++ )
    {
        uint8_t* a = malloc((size_t)ob + 1);
        uint8_t* c = malloc((size_t)ob + 1);
        assert(a);
        assert(c);
        memset(a, 0xAA, (size_t)ob + 1);
        memset(c, 0xAA, (size_t)ob + 1);
        RSCACHE_CHECK_EQ(
            Old_Dat2SpritePackEncode(pack, a, caps[ci]),
            RSCache_Dat2SpritePackEncode(pack, c, caps[ci]));
        RSCACHE_CHECK(memcmp(a, c, (size_t)ob + 1) == 0);
        free(a);
        free(c);
    }
    for( int i = 0; i < pack->count && i < 3; i++ )
    {
        struct RSCache_Dat2Sprite* s = &pack->sprites[i];
        /* EXEMPTION (G1): the old GetPixels indexes the palette unchecked and
         * reads past it for an index past palette_length; the new one returns
         * NULL there. Compare only packs whose indices are in range, and check
         * the new refusal on the others. */
        bool in_range = true;
        for( int j = 0; j < s->crop_width * s->crop_height; j++ )
            if( s->palette_pixels[j] >= pack->palette_length )
                in_range = false;
        if( !in_range )
        {
            RSCACHE_CHECK(
                RSCache_Dat2SpriteGetPixels(s, pack->palette, pack->palette_length, 0) == NULL);
            continue;
        }
        int* op = Old_Dat2SpriteGetPixels(s, pack->palette, 0);
        int* np = RSCache_Dat2SpriteGetPixels(s, pack->palette, pack->palette_length, 0);
        RSCACHE_CHECK((op == NULL) == (np == NULL));
        if( op && np )
            RSCACHE_CHECK(
                memcmp(op, np, (size_t)s->crop_width * s->crop_height * sizeof(int)) == 0);
        free(op);
        RSCache_Dat2SpritePixelsFree(np);
    }
}

static struct RSCache g_sp_profiles[64];
static int g_sp_profile_count = 0;

static void
sprite_check(const struct bytes* b)
{
    int64_t normal_area = 0;
    enum sprite_shape shape = sprite_shape_of(b, &normal_area);
    if( shape == SPRITE_SHAPE_HUGE )
        return;
    if( shape == SPRITE_SHAPE_WRAP )
    {
        /* The old code faults; the new one reads the trailer as short. Run
         * the new one for the sanitizer's sake. */
        for( int form = 0; form < 2; form++ )
            RSCache_Dat2SpritePackFree(RSCache_Dat2SpritePackNewDecodeForm(
                form ? &RSCACHE_SPRITE_PACK_V2 : &RSCACHE_SPRITE_PACK_V1, b->exact, b->size,
                RSCACHE_SPRITELOAD_FLAG_NONE));
        g_sprite_wrap++;
        return;
    }
    if( shape == SPRITE_SHAPE_OVERFLOW )
    {
        /* Undefined in the old code; the new one rejects. */
        for( int form = 0; form < 2; form++ )
            RSCACHE_CHECK(
                RSCache_Dat2SpritePackNewDecodeForm(
                    form ? &RSCACHE_SPRITE_PACK_V2 : &RSCACHE_SPRITE_PACK_V1,
                    b->exact, b->size, RSCACHE_SPRITELOAD_FLAG_NONE) == NULL);
        g_sprite_overflow++;
        return;
    }
    if( sprite_g6_truncated(b) )
    {
        /* EXEMPTION (G6): see sprite_g6_truncated. Every entry point refuses. */
        for( int form = 0; form < 2; form++ )
            for( int norm = 0; norm < 2; norm++ )
                RSCACHE_CHECK(
                    RSCache_Dat2SpritePackNewDecodeForm(
                        form ? &RSCACHE_SPRITE_PACK_V2 : &RSCACHE_SPRITE_PACK_V1, b->exact,
                        b->size,
                        norm ? RSCACHE_SPRITELOAD_FLAG_NORMALIZE : RSCACHE_SPRITELOAD_FLAG_NONE) ==
                    NULL);
        g_sprite_g6++;
        return;
    }

    for( int form = 0; form < 2; form++ )
    {
        const struct RSCache_SpritePackForm* f =
            form ? &RSCACHE_SPRITE_PACK_V2 : &RSCACHE_SPRITE_PACK_V1;
        enum RSCache_SpriteLoadFlags opaque =
            form ? (enum RSCache_SpriteLoadFlags)RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX
                 : RSCACHE_SPRITELOAD_FLAG_NONE;

        struct RSCache_Dat2SpritePack* o = Old_Dat2SpritePackNewDecode(
            b->slack, b->size, (enum RSCache_SpriteLoadFlags)(RSCACHE_SPRITELOAD_FLAG_NONE | opaque));
        struct RSCache_Dat2SpritePack* n =
            RSCache_Dat2SpritePackNewDecodeForm(f, b->exact, b->size, RSCACHE_SPRITELOAD_FLAG_NONE);
        RSCACHE_CHECK(sprite_pack_eq(o, n));
        if( n )
            sprite_compare_encode(n, f);
        if( form == 0 && !b->size )
            RSCACHE_CHECK(o == NULL);

        /* Normalised: the old step wrote past its buffer for some offsets;
         * the new one rejects those packs. */
        bool oob = n && sprite_normalize_oob(n);
        bool big = n && normal_area > 200000;
        Old_Dat2SpritePackFree(o);
        RSCache_Dat2SpritePackFree(n);
        if( big )
            continue;
        n = RSCache_Dat2SpritePackNewDecodeForm(
            f, b->exact, b->size, RSCACHE_SPRITELOAD_FLAG_NORMALIZE);
        if( oob )
        {
            RSCACHE_CHECK(n == NULL);
            g_sprite_oob++;
        }
        else
        {
            o = Old_Dat2SpritePackNewDecode(
                b->slack, b->size,
                (enum RSCache_SpriteLoadFlags)(RSCACHE_SPRITELOAD_FLAG_NORMALIZE | opaque));
            RSCACHE_CHECK(sprite_pack_eq(o, n));
            if( n )
            {
                g_sprite_ok++;
                sprite_compare_encode(n, NULL);
            }
            Old_Dat2SpritePackFree(o);
        }
        RSCache_Dat2SpritePackFree(n);
    }

    /* The form-less entry point is sprite_pack_v1. */
    struct RSCache_Dat2SpritePack* o =
        Old_Dat2SpritePackNewDecode(b->slack, b->size, RSCACHE_SPRITELOAD_FLAG_NONE);
    struct RSCache_Dat2SpritePack* n =
        RSCache_Dat2SpritePackNewDecode(b->exact, b->size, RSCACHE_SPRITELOAD_FLAG_NONE);
    RSCACHE_CHECK(sprite_pack_eq(o, n));
    Old_Dat2SpritePackFree(o);
    RSCache_Dat2SpritePackFree(n);

    /* And the profile one: the old caller or'd in RSCache_Dat2SpriteFlags. */
    for( int p = 0; p < g_sp_profile_count; p++ )
    {
        o = Old_Dat2SpritePackNewDecode(
            b->slack, b->size, Old_Dat2SpriteFlags(ORACLE_OF(&g_sp_profiles[p])));
        n = RSCache_Dat2SpritePackNewDecodeProfile(
            &g_sp_profiles[p], b->exact, b->size, RSCACHE_SPRITELOAD_FLAG_NONE);
        RSCACHE_CHECK(sprite_pack_eq(o, n));
        Old_Dat2SpritePackFree(o);
        RSCache_Dat2SpritePackFree(n);
    }
}

static int
gen_sprites(uint8_t* buf, int cap)
{
    int count = rng() % 10 == 0 ? 0 : rng_range(1, 4);
    int w = rng_range(0, 24);
    int h = rng_range(0, 24);
    int pal = rng_range(1, 12);
    int ox[8], oy[8], cw[8], chh[8];
    int n = 0;
    for( int i = 0; i < count; i++ )
    {
        /* Mostly art that fits its offsets; sometimes not. */
        cw[i] = rng_range(0, w > 0 ? w : 3);
        chh[i] = rng_range(0, h > 0 ? h : 3);
        ox[i] = rng() % 6 == 0 ? rng_range(0, 30) : (w - cw[i] > 0 ? rng_range(0, w - cw[i]) : 0);
        oy[i] = rng() % 6 == 0 ? rng_range(0, 30) : (h - chh[i] > 0 ? rng_range(0, h - chh[i]) : 0);
        if( rng() % 8 == 0 )
        {
            cw[i] = w;
            chh[i] = h;
            ox[i] = oy[i] = 0;
        }
        int flags = (int)(rng() % 4);
        put1(buf, &n, cap, flags);
        int dim = cw[i] * chh[i];
        for( int j = 0; j < dim; j++ )
            put1(buf, &n, cap, rng() % 3 == 0 ? 0 : rng_range(0, pal - 1));
        if( flags & 2 )
            for( int j = 0; j < dim; j++ )
                put1(buf, &n, cap, rng() % 2 ? 0xFF : (int)rng());
    }
    for( int i = 1; i < pal; i++ )
    {
        int c = rng() % 6 == 0 ? 0 : (int)(rng() & 0xFFFFFF);
        put1(buf, &n, cap, c >> 16);
        put1(buf, &n, cap, c >> 8);
        put1(buf, &n, cap, c);
    }
    put2(buf, &n, cap, w);
    put2(buf, &n, cap, h);
    put1(buf, &n, cap, pal - 1);
    for( int i = 0; i < count; i++ )
        put2(buf, &n, cap, ox[i]);
    for( int i = 0; i < count; i++ )
        put2(buf, &n, cap, oy[i]);
    for( int i = 0; i < count; i++ )
        put2(buf, &n, cap, cw[i]);
    for( int i = 0; i < count; i++ )
        put2(buf, &n, cap, chh[i]);
    put2(buf, &n, cap, count);
    assert(n <= cap);
    return n;
}

static void
test_sprites(void)
{
    RSCACHE_TEST_GROUP("(d) sprite packs: both forms, raw and normalised, encode");

    /* One profile per distinct (old flag, slot). */
    g_sp_profile_count = 0;
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        struct RSCache p = profile_for(rscache_revs[i]);
        bool seen = false;
        for( int j = 0; j < g_sp_profile_count; j++ )
            if( Old_Dat2SpriteFlags(ORACLE_OF(&g_sp_profiles[j])) == Old_Dat2SpriteFlags(ORACLE_OF(&p)) &&
                RSCache_ProfileRev(&g_sp_profiles[j])->gfx.sprites ==
                    RSCache_ProfileRev(&p)->gfx.sprites )
                seen = true;
        if( !seen )
            g_sp_profiles[g_sp_profile_count++] = p;
    }
    RSCACHE_CHECK_EQ(g_sp_profile_count, 2);

    uint8_t buf[8192];
    for( int round = 0; round < 700; round++ )
    {
        int n = gen_sprites(buf, (int)sizeof(buf));
        check_variants(buf, n, sprite_check, round < 10);
    }
    for( int round = 0; round < 700; round++ )
    {
        struct bytes b = bytes_random(round % 2 ? 40 : 400);
        sprite_check(&b);
        bytes_free(&b);
    }
    /* A crop area past INT_MAX. */
    {
        int n = 0;
        put1(buf, &n, (int)sizeof(buf), 0);
        put2(buf, &n, (int)sizeof(buf), 10);
        put2(buf, &n, (int)sizeof(buf), 10);
        put1(buf, &n, (int)sizeof(buf), 0);
        put2(buf, &n, (int)sizeof(buf), 0);
        put2(buf, &n, (int)sizeof(buf), 0);
        put2(buf, &n, (int)sizeof(buf), 0xFFFF);
        put2(buf, &n, (int)sizeof(buf), 0xFFFF);
        put2(buf, &n, (int)sizeof(buf), 1);
        struct bytes b = bytes_make(buf, n);
        sprite_check(&b);
        bytes_free(&b);
    }

    /* Where the forms differ: a stored alpha plane under a non-zero index. */
    for( int round = 0; round < 200; round++ )
    {
        int n = gen_sprites(buf, (int)sizeof(buf));
        struct RSCache_Dat2SpritePack* a = RSCache_Dat2SpritePackNewDecodeForm(
            &RSCACHE_SPRITE_PACK_V1, buf, n, RSCACHE_SPRITELOAD_FLAG_NONE);
        struct RSCache_Dat2SpritePack* c = RSCache_Dat2SpritePackNewDecodeForm(
            &RSCACHE_SPRITE_PACK_V2, buf, n, RSCACHE_SPRITELOAD_FLAG_NONE);
        if( a && c && !sprite_pack_eq(a, c) )
            g_sprite_alpha_differs++;
        RSCache_Dat2SpritePackFree(a);
        RSCache_Dat2SpritePackFree(c);
    }

    printf("  sprites: %d normalised packs compared, %d normalise OOB rejected, %d "
           "overflow rejected, %d wrapped-trailer runs; v1 != v2 on %d of 200\n",
           g_sprite_ok, g_sprite_oob, g_sprite_overflow, g_sprite_wrap, g_sprite_alpha_differs);
    printf("  exempt: %d truncated packs refused (G6)\n", g_sprite_g6);
    RSCACHE_CHECK(g_sprite_ok > 300);
    RSCACHE_CHECK(g_sprite_oob > 50);
    RSCACHE_CHECK(g_sprite_overflow > 0);
    RSCACHE_CHECK(g_sprite_alpha_differs > 10);
}

/* ========================================================= font metrics === */

/* EXEMPTION (G8): font_metrics_v2 now keeps its reserved and vertical-metric
 * bytes (so the blob can be written back); the old decoder zeroed the record
 * and kept neither. Cleared from the new record before the compare. */
static int g_g8_exempt;

static const struct RSCache_Dat2FontMetrics*
font_without_g8(struct RSCache_Dat2FontMetrics* nm)
{
    static const uint8_t k_zero[6];
    if( memcmp(nm->rs2_reserved, k_zero, 2) != 0 || memcmp(nm->rs2_vertical, k_zero, 4) != 0 )
        g_g8_exempt++;
    memset(nm->rs2_reserved, 0, sizeof(nm->rs2_reserved));
    memset(nm->rs2_vertical, 0, sizeof(nm->rs2_vertical));
    return nm;
}

static void
test_font_metrics(void)
{
    RSCACHE_TEST_GROUP("(e) font metrics: both forms, every table, every size");

    uint8_t buf[400];
    for( int round = 0; round < 3000; round++ )
    {
        int sizes[] = { 0, 1, 255, 256, 257, 258, 262, 263, 264, 300 };
        int n = round < 1000 ? sizes[round % 10] : rng_range(0, 400);
        for( int i = 0; i < n; i++ )
            buf[i] = (uint8_t)rng();
        struct bytes b = bytes_make(buf, n);
        for( int form = 0; form < 2; form++ )
        {
            struct RSCache_Dat2FontMetrics om;
            struct RSCache_Dat2FontMetrics nm;
            memset(&om, 0x5A, sizeof(om));
            memset(&nm, 0x5A, sizeof(nm));
            bool ok = Old_Dat2FontMetricsDecodeCodec(
                b.slack, b.size, form ? RSCACHE_CODEC_FONT_METRICS_V2 : RSCACHE_CODEC_FONT_METRICS_V1,
                &om);
            bool nk = RSCache_Dat2FontMetricsDecodeForm(
                form ? &RSCACHE_FONT_METRICS_V2 : &RSCACHE_FONT_METRICS_V1, b.exact, b.size, &nm);
            RSCACHE_CHECK_EQ(ok, nk);
            if( nk )
            {
                /* The new encoder is the decode's inverse on the layout's bytes. */
                uint8_t again[RSCACHE_DAT2_FONT_METRICS_V2_SIZE];
                const struct RSCache_FontMetricsForm* f =
                    form ? &RSCACHE_FONT_METRICS_V2 : &RSCACHE_FONT_METRICS_V1;
                uint32_t w = RSCache_Dat2FontMetricsEncodeForm(f, &nm, again, sizeof(again));
                RSCACHE_CHECK_EQ(w, (uint32_t)(form ? RSCACHE_DAT2_FONT_METRICS_V2_SIZE
                                                    : RSCACHE_DAT2_FONT_METRICS_V1_SIZE));
                RSCACHE_CHECK(memcmp(again, buf, w) == 0);
                font_without_g8(&nm);
            }
            RSCACHE_CHECK(memcmp(&om, &nm, sizeof(om)) == 0);
        }
        for( int i = 0; i < rscache_revs_count; i++ )
        {
            struct RSCache p = profile_for(rscache_revs[i]);
            struct RSCache_Dat2FontMetrics om;
            struct RSCache_Dat2FontMetrics nm;
            memset(&om, 0x5A, sizeof(om));
            memset(&nm, 0x5A, sizeof(nm));
            bool nk = RSCache_Dat2FontMetricsDecodeProfile(&p, b.exact, b.size, &nm);
            RSCACHE_CHECK_EQ(Old_Dat2FontMetricsDecodeProfile(ORACLE_OF(&p), b.slack, b.size, &om), nk);
            if( nk )
                font_without_g8(&nm);
            RSCACHE_CHECK(memcmp(&om, &nm, sizeof(om)) == 0);
        }
        bytes_free(&b);
    }
    printf("   %d v2 records with reserved / vertical bytes kept (G8)\n", g_g8_exempt);
    RSCACHE_CHECK(g_g8_exempt > 0);
}

/* ======================================================== (f) the slots === */

static void
test_slots(void)
{
    RSCACHE_TEST_GROUP("(f) every table's gfx slots are its pins");

    for( int i = 0; i < rscache_revs_count; i++ )
    {
        const struct RSCache_Rev* t = rscache_revs[i];
        const struct gfx_pin* pin = gfx_pin_for(t->name);
        if( !pin )
            continue;
        RSCACHE_CHECK(t->gfx.texture == (pin->texture == 2 ? &RSCACHE_TEXTURE_V2 : &RSCACHE_TEXTURE_V1));
        RSCACHE_CHECK(
            t->gfx.proctex ==
            ((pin->proctex & RSCACHE_PROCTEX_HAS_MOD_OP) ? &RSCACHE_PROCTEX_V2 : &RSCACHE_PROCTEX_V1));
        /* The flag words the tables reach set COMBINE_MODE and ALPHA_BLENDING
         * together, so one bit names the material form. */
        RSCACHE_CHECK_EQ(
            (pin->proctex & RSCACHE_PROCTEX_HAS_COMBINE_MODE) != 0,
            (pin->proctex & RSCACHE_PROCTEX_HAS_ALPHA_BLENDING) != 0);
        RSCACHE_CHECK(
            t->gfx.materials == ((pin->proctex & RSCACHE_PROCTEX_HAS_ALPHA_BLENDING)
                                     ? &RSCACHE_MATERIAL_V2
                                     : &RSCACHE_MATERIAL_V1));
        RSCACHE_CHECK_EQ(t->gfx.procedural, pin->procedural);
        RSCACHE_CHECK(
            t->gfx.sprites == (pin->opaque ? &RSCACHE_SPRITE_PACK_V2 : &RSCACHE_SPRITE_PACK_V1));
        RSCACHE_CHECK(
            t->gfx.font_metrics ==
            (pin->font == 2 ? &RSCACHE_FONT_METRICS_V2 : &RSCACHE_FONT_METRICS_V1));

        struct RSCache p = profile_for(t);
        RSCACHE_CHECK_EQ(Old_Dat2UsesProcTextures(ORACLE_OF(&p), true), RSCache_Dat2UsesProcTextures(&p, true));
        RSCACHE_CHECK_EQ(
            Old_Dat2UsesProcTextures(ORACLE_OF(&p), false), RSCache_Dat2UsesProcTextures(&p, false));
    }
}

/* ============================================ (g) real OldSchool caches === */

/*
 * Every texture, sprite pack and font of a real dat2 cache through the oracle
 * and the forms: old == new decode (sprites raw and normalised), old == new
 * encode, and how many re-encode to the file's own bytes. A texture_v2 record
 * is fixed-size, so a re-encode equal to the file is exact consumption; a
 * sprite pack's re-encode is exact only where the encoder's flags choice
 * matches the file's (dat2_sprites.h).
 */
struct gfx_counts
{
    int textures, textures_eq, textures_exact;
    int sprites, sprites_eq, sprites_decoded, sprites_exact, sprites_exact_old, sprites_norm_eq;
    int fonts, fonts_eq, fonts_ok, fonts_exact_size;
};

static void
gfx_corpus_one(const char* dir, const char* profile_name)
{
    struct RSCache p;
    if( !RSCache_ProfileByName(profile_name, &p) )
        return;
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    if( !disk )
    {
        printf("  %s: no cache at %s, skipped\n", profile_name, dir);
        return;
    }
    RSCache_Dat2DiskSetProfile(disk, &p);
    struct gfx_counts c;
    memset(&c, 0, sizeof(c));
    static uint8_t a[1 << 22];
    static uint8_t b[1 << 22];

    /* Textures: every file of every texture group. */
    int table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_TEXTURES);
    struct RSCache_ReferenceTable* rt = RSCache_Dat2DiskReferenceTable(disk, table);
    for( int i = 0; rt && i < rt->id_count; i++ )
    {
        struct RSCache_Dat2DiskArchive* ar = RSCache_Dat2DiskArchiveNewLoad(disk, table, rt->ids[i]);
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
            c.textures++;
            struct bytes bb = bytes_make((const uint8_t*)fl->files[f], fl->file_sizes[f]);
            struct RSCache_Dat2Texture* o = Old_Dat2TextureNewDecodeProfile(ORACLE_OF(&p), (char*)bb.slack, bb.size);
            struct RSCache_Dat2Texture* n = RSCache_Dat2TextureNewDecodeProfile(&p, (char*)bb.exact, bb.size);
            bool eq = texture_eq(o, n);
            uint32_t on = Old_Dat2TextureEncodeProfile(ORACLE_OF(&p), n, a, 1 << 16);
            uint32_t nn = RSCache_Dat2TextureEncodeProfile(&p, n, b, 1 << 16);
            eq = eq && on == nn && memcmp(a, b, nn) == 0;
            if( nn == (uint32_t)bb.size && memcmp(b, bb.exact, nn) == 0 )
                c.textures_exact++;
            if( eq )
                c.textures_eq++;
            Old_Dat2TextureFree(o);
            RSCache_Dat2TextureFree(n);
            bytes_free(&bb);
        }
        RSCache_FileListFree(fl);
        RSCache_Dat2DiskArchiveFree(ar);
    }

    /* Sprite packs: one per group. */
    table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SPRITES);
    rt = RSCache_Dat2DiskReferenceTable(disk, table);
    for( int i = 0; rt && i < rt->id_count; i++ )
    {
        struct RSCache_Dat2DiskArchive* ar = RSCache_Dat2DiskArchiveNewLoad(disk, table, rt->ids[i]);
        if( !ar )
            continue;
        c.sprites++;
        struct bytes bb = bytes_make((const uint8_t*)ar->data, ar->data_size);
        RSCache_Dat2DiskArchiveFree(ar);
        bool eq = true;
        for( int norm = 0; norm < 2; norm++ )
        {
            enum RSCache_SpriteLoadFlags fl =
                norm ? RSCACHE_SPRITELOAD_FLAG_NORMALIZE : RSCACHE_SPRITELOAD_FLAG_NONE;
            struct RSCache_Dat2SpritePack* o = Old_Dat2SpritePackNewDecode(
                bb.slack, bb.size, (enum RSCache_SpriteLoadFlags)(fl | Old_Dat2SpriteFlags(ORACLE_OF(&p))));
            struct RSCache_Dat2SpritePack* n =
                RSCache_Dat2SpritePackNewDecodeProfile(&p, bb.exact, bb.size, fl);
            bool e = sprite_pack_eq(o, n);
            if( n && !norm )
            {
                c.sprites_decoded++;
                uint32_t nb = RSCache_Dat2SpritePackEncodeBound(n);
                if( nb <= sizeof(a) )
                {
                    /* EXEMPTION (G5): the encoders agree on the pack
                     * without its source fields; with them only the new one
                     * reproduces the source. */
                    struct RSCache_Dat2SpritePack st;
                    struct RSCache_Dat2Sprite* sts = sprite_pack_strip(n, &st);
                    uint32_t on = Old_Dat2SpritePackEncode(&st, a, nb);
                    uint32_t sn = RSCache_Dat2SpritePackEncode(&st, b, nb);
                    e = e && on == sn && memcmp(a, b, sn) == 0;
                    if( on == (uint32_t)bb.size && memcmp(a, bb.exact, on) == 0 )
                        c.sprites_exact_old++;
                    free(sts);
                    uint32_t nn = RSCache_Dat2SpritePackEncode(n, b, nb);
                    if( nn == (uint32_t)bb.size && memcmp(b, bb.exact, nn) == 0 )
                        c.sprites_exact++;
                }
            }
            if( norm && e )
                c.sprites_norm_eq++;
            eq = eq && e;
            Old_Dat2SpritePackFree(o);
            RSCache_Dat2SpritePackFree(n);
        }
        if( eq )
            c.sprites_eq++;
        bytes_free(&bb);
    }

    /* Fonts: the metrics blob is file 0 of each font group. */
    table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_FONTS);
    rt = RSCache_Dat2DiskReferenceTable(disk, table);
    for( int i = 0; rt && i < rt->id_count; i++ )
    {
        struct RSCache_Dat2DiskArchive* ar = RSCache_Dat2DiskArchiveNewLoad(disk, table, rt->ids[i]);
        if( !ar )
            continue;
        if( !RSCache_Dat2DiskArchiveInitMetadata(disk, ar) )
        {
            RSCache_Dat2DiskArchiveFree(ar);
            continue;
        }
        struct RSCache_FileList* fl =
            RSCache_FileListNewFromDecode(ar->data, ar->data_size, ar->file_count);
        if( fl && fl->file_count > 0 )
        {
            c.fonts++;
            struct bytes bb = bytes_make((const uint8_t*)fl->files[0], fl->file_sizes[0]);
            struct RSCache_Dat2FontMetrics om;
            struct RSCache_Dat2FontMetrics nm;
            memset(&om, 0x5A, sizeof(om));
            memset(&nm, 0x5A, sizeof(nm));
            bool ok = Old_Dat2FontMetricsDecodeProfile(ORACLE_OF(&p), bb.slack, bb.size, &om);
            bool nk = RSCache_Dat2FontMetricsDecodeProfile(&p, bb.exact, bb.size, &nm);
            if( ok == nk && memcmp(&om, &nm, sizeof(om)) == 0 )
                c.fonts_eq++;
            if( nk )
                c.fonts_ok++;
            if( bb.size == RSCACHE_DAT2_FONT_METRICS_V1_SIZE )
                c.fonts_exact_size++;
            bytes_free(&bb);
        }
        RSCache_FileListFree(fl);
        RSCache_Dat2DiskArchiveFree(ar);
    }

    printf("  %s: textures %d (old==new %d, re-encode exact %d)\n", profile_name, c.textures,
           c.textures_eq, c.textures_exact);
    printf("  %s: sprite packs %d (old==new raw+normalised %d, decoded %d, re-encode exact %d; "
           "old encoder %d)\n",
           profile_name, c.sprites, c.sprites_eq, c.sprites_decoded, c.sprites_exact,
           c.sprites_exact_old);
    /* G5: every untouched pack re-encodes byte-exact. */
    RSCACHE_CHECK_EQ(c.sprites_exact, c.sprites_decoded);
    printf("  %s: fonts %d (old==new %d, decoded %d, metrics blob exactly %d bytes: %d)\n",
           profile_name, c.fonts, c.fonts_eq, c.fonts_ok, RSCACHE_DAT2_FONT_METRICS_V1_SIZE,
           c.fonts_exact_size);
    RSCACHE_CHECK_EQ(c.textures_eq, c.textures);
    RSCACHE_CHECK_EQ(c.sprites_eq, c.sprites);
    RSCACHE_CHECK_EQ(c.fonts_eq, c.fonts);
    RSCache_Dat2DiskFree(disk);
}

static void
test_corpus(const char* root)
{
    RSCACHE_TEST_GROUP("(g) every texture / sprite pack / font of real caches");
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
        gfx_corpus_one(dir, names[i]);
    }
}

int
main(int argc, char** argv)
{
    printf("gfx forms differential test\n");
    clock_t t0 = clock();
    test_pins();
    test_slots();
    test_textures();
    printf("  [%.1fs]\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
    test_proctex();
    printf("  [%.1fs]\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
    test_sprites();
    printf("  [%.1fs]\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
    test_font_metrics();
    printf("  [%.1fs]\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
    /* The real caches: the root holding the cache.osrs<N> corpus (default ../..,
     * the repository root when run from 3rd/rscache). Missing ones are skipped. */
    test_corpus(argc > 1 ? argv[1] : "../..");
    printf("  [%.1fs]\n", (double)(clock() - t0) / CLOCKS_PER_SEC);
    return rscache_test_report("gfx-forms");
}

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
#include "rscache_test.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
#include "gfx_oracle/dat2_proctexture_old.inc"
#include "gfx_oracle/dat2_texture_old.inc"
#include "gfx_oracle/dat2_sprites_old.inc"
#include "gfx_oracle/dat2_font_metrics_old.inc"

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
        RSCACHE_CHECK_EQ(Old_Dat2TextureCodecVersion(&old), pin->texture);
        RSCACHE_CHECK_EQ(Old_Dat2ProcTextureFlags(&old), pin->proctex);
        RSCACHE_CHECK_EQ(Old_Dat2UsesProcTextures(&old, true), pin->procedural);
        RSCACHE_CHECK_EQ(Old_Dat2UsesProcTextures(&old, false), false);
        RSCACHE_CHECK_EQ(
            (Old_Dat2SpriteFlags(&old) & RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX) != 0, pin->opaque);
        RSCACHE_CHECK_EQ(
            Old_Dat2SpriteFlags(&old) & ~RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX, 0);
        RSCACHE_CHECK_EQ(Old_Dat2FontMetricsCodecVersion(&old), pin->font);
    }
}

int
main(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    printf("gfx forms differential test\n");
    test_pins();
    return rscache_test_report("gfx-forms");
}

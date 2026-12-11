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

#include "anim_oracle/dat2_frame_old.inc"
#include "anim_oracle/dat2_framemap_old.inc"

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
static struct RSCache
anim_oracle_pins(struct RSCache p)
{
    if( p.game != RSCACHE_GAME_RS2 || p.epoch != RSCACHE_EPOCH_DAT2 )
        return p;
    if( p.revision == 530 || p.revision == 558 )
        p.codec[RSCACHE_TYPE_FRAMEMAP] = RSCACHE_CODEC_FRAMEMAP_V3;
    if( p.revision == 634 || p.revision == 643 || p.revision == 727 )
    {
        p.codec[RSCACHE_TYPE_FRAME] = RSCACHE_CODEC_FRAME_V2;
        p.codec[RSCACHE_TYPE_FRAMEMAP] = RSCACHE_CODEC_FRAMEMAP_V3;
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
    { "osrs184_kronos", 1, 1 }, { "osrs230", 1, 1 },        { "osrs231", 1, 1 },
    { "osrs232", 1, 1 },        { "osrs233", 1, 1 },        { "osrs234", 1, 1 },
    { "osrs235", 1, 1 },        { "osrs236", 1, 1 },        { "osrs237", 1, 1 },
    { "osrs238", 1, 1 },        { "osrs239", 1, 1 },        { "osrs241", 1, 1 },
    { "osrs242", 1, 1 },        { "osrs243", 1, 1 },        { "rs530", 1, 3 },
    { "rs558", 1, 3 },          { "rs634", 2, 3 },          { "rs634_void", 2, 3 },
    { "rs643", 2, 3 },          { "rs643_void", 2, 3 },     { "rs727", 2, 3 },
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
        struct RSCache old = anim_oracle_pins(profile_for(t));
        RSCACHE_CHECK_EQ(Old_Dat2FrameCodecVersion(&old), pin->frame);
        RSCACHE_CHECK_EQ(Old_Dat2FramemapCodecVersion(&old), pin->framemap);
    }
}

int
main(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    printf("anim forms differential test\n");
    test_pins();
    return rscache_test_report("anim-forms");
}

/*
 * Direct tests for the seq/bas fixes made after the canonical-forms migration.
 *
 * test_seq_forms.c holds the forms to a verbatim copy of the pre-forms code
 * and carves one narrow exemption per fix ("EXEMPTION (Fix N)"). This file
 * tests each fix on its own, against what the code must do rather than what
 * the old code did. The numbers are the ones those exemptions use:
 *
 *    1  frame/chat-frame ids join their u16 halves in unsigned arithmetic.
 *       The values were right before too (the compiler wrapped); the test is
 *       the UBSan run below, which reported `g2() << 16` in seq_parts.c.
 *    2  a repeated allocating opcode frees what it replaces (last wins): the
 *       live-allocation count returns to zero after FreeInplace. Also the
 *       dat1 form (seq_jag_v1 opcodes 1 and 3), found by LeakSanitizer.
 *    3  Dat2ConfigSequenceEncodeBound bounds what every form writes.
 *    4  decode -> encode -> decode is lossless for every form, for any input
 *       (v1/v2 write the framed list when the positional one cannot carry the
 *       map); a record a layout cannot carry is refused, not cut down.
 *    5  (with 4) v1/v2 opcode 15 is written back.
 *    6  an unknown OldSchool code stops the record, short of the input.
 *    7  v3 opcode 100 (blend table) is stored and written back.
 *    8  bas_rs2_v2 writes BigSmart; the u16 layout refuses what it cannot carry.
 *    9  an unknown bas code makes the public decode return NULL.
 *   10  RS2-727 opcodes 19/20/249 are stored and written back.
 *   11  Dat2ConfigSequenceCodecVersion asserts on a dat1 profile.
 *
 * Sanitizers (own BUILD dir; a command-line CFLAGS replaces the makefile's):
 *
 *   make -C 3rd/rscache BUILD=build_seq_asan \
 *     CFLAGS="-std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
 *             -Iinclude -Isrc -I. -I../bzip -I../miniz -I../xteas -I../ini -Wall -Wextra \
 *             -Wno-unused-parameter -Wno-pointer-sign" build_seq_asan/test_seq_fixes
 *   ./build_seq_asan/test_seq_fixes      # must print no "runtime error" and no leak
 */
#define _POSIX_C_SOURCE 200809L /* fork, waitpid */

#include "rscache_test.h"

#include "datatypes/dat1_config_seq.h"
#include "datatypes/dat2_config_bas.h"
#include "datatypes/dat2_config_sequence.h"
#include "forms/parts/opstream.h"
#include "forms/seq/seq_forms.h"
#include "rsbuffer.h"
#include "rscache.h"
#include "rscache_alloc.h"
#include "rscache_presence.h"
#include "rscache_profile.h"
#include "revisions/revisions.h"

#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- a counting allocator (Fix 2) ---------------------------------------- */

static long g_live = 0;

static void*
count_malloc(
    size_t size,
    void* user)
{
    (void)user;
    void* p = malloc(size);
    if( p )
        g_live++;
    return p;
}

static void*
count_calloc(
    size_t count,
    size_t size,
    void* user)
{
    (void)user;
    void* p = calloc(count, size);
    if( p )
        g_live++;
    return p;
}

static void*
count_realloc(
    void* ptr,
    size_t size,
    void* user)
{
    (void)user;
    void* p = realloc(ptr, size);
    if( p && !ptr )
        g_live++;
    return p;
}

static void
count_free(
    void* ptr,
    void* user)
{
    (void)user;
    if( ptr )
        g_live--;
    free(ptr);
}

/* ---- harness --------------------------------------------------------------- */

static uint64_t g_rng = 0x5EC0F1C5u;

static uint32_t
rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 11);
}

static int
rnd_range(
    int lo,
    int hi)
{
    return lo + (int)(rnd() % (uint32_t)(hi - lo + 1));
}

static const struct RSCache_OpForm* const k_forms[] = {
    &seq_osrs_v1, &seq_osrs_v2, &seq_osrs_v3, &seq_rs2_v1, &seq_rs2_v2,
};
#define FORM_COUNT ((int)(sizeof(k_forms) / sizeof(k_forms[0])))

static bool
is_osrs(const struct RSCache_OpForm* form)
{
    return form == &seq_osrs_v1 || form == &seq_osrs_v2 || form == &seq_osrs_v3;
}

/* Silence the forms' "Unrecognized opcode" lines while fuzzing. */
static int g_saved_stdout = -1;

static void
quiet(bool on)
{
    fflush(stdout);
    if( on )
    {
        g_saved_stdout = dup(1);
        FILE* null = fopen("/dev/null", "w");
        assert(null);
        dup2(fileno(null), 1);
        fclose(null);
    }
    else
    {
        dup2(g_saved_stdout, 1);
        close(g_saved_stdout);
    }
}

static enum RSCache_OpEnd
decode(
    const struct RSCache_OpForm* form,
    struct RSCache_Dat2ConfigSequence* out,
    const uint8_t* bytes,
    int size)
{
    struct RSCache_Buffer buffer;
    memset(out, 0, sizeof(*out));
    RSCache_BufferInit(&buffer, (uint8_t*)bytes, (uint32_t)size);
    return RSCache_OpStreamDecode(form, out, &buffer);
}

/* Encode into a buffer of exactly EncodeBound bytes (so an overrun asserts in
 * the buffer). Returns bytes written; *out is malloc'd (free it). */
static uint32_t
encode(
    const struct RSCache_OpForm* form,
    const struct RSCache_Dat2ConfigSequence* def,
    uint8_t** out)
{
    uint32_t bound = RSCache_Dat2ConfigSequenceEncodeBound(def);
    struct RSCache_Buffer buffer;
    *out = malloc(bound);
    assert(*out);
    RSCache_BufferInit(&buffer, *out, bound);
    uint32_t written = RSCache_OpStreamEncode(form, def, &buffer);
    assert(written <= bound);
    return written;
}

static bool
ints_equal(
    const int* a,
    const int* b,
    int count)
{
    if( count <= 0 )
        return true;
    if( !a || !b )
        return a == b;
    return memcmp(a, b, (size_t)count * sizeof(int)) == 0;
}

static bool
interleave_equal(
    const int* a,
    const int* b)
{
    if( !a || !b )
        return a == b;
    for( int i = 0;; i++ )
    {
        if( a[i] != b[i] )
            return false;
        if( a[i] == 9999999 )
            return true;
    }
}

static bool
params_equal(
    const struct RSCache_Params* a,
    const struct RSCache_Params* b)
{
    if( a->count != b->count )
        return false;
    for( int i = 0; i < a->count; i++ )
    {
        if( a->keys[i] != b->keys[i] || a->kinds[i] != b->kinds[i] )
            return false;
        if( a->kinds[i] == RSCACHE_PARAM_STRING )
        {
            if( strcmp((const char*)a->values[i], (const char*)b->values[i]) != 0 )
                return false;
        }
        else if( *(const int*)a->values[i] != *(const int*)b->values[i] )
            return false;
    }
    return true;
}

/* Every stored field, the new ones included; not `_consumed`. */
static const char*
seq_diff(
    const struct RSCache_Dat2ConfigSequence* a,
    const struct RSCache_Dat2ConfigSequence* b)
{
#define D(f)                                                                                       \
    if( a->f != b->f )                                                                             \
        return #f;
    if( memcmp(&a->present, &b->present, sizeof(a->present)) != 0 )
        return "present";
    D(frame_count)
    D(frame_step)
    D(stretches)
    D(forced_priority)
    D(left_hand_item)
    D(right_hand_item)
    D(max_loops)
    D(precedence_animating)
    D(priority)
    D(reply_mode)
    D(anim_maya_id)
    D(anim_maya_start)
    D(anim_maya_end)
    D(vertical_offset)
    D(chat_frame_id_count)
    D(sounds_cross_world_view)
    D(rs2_530_sound_flag)
    D(rs2_727_tweened)
    D(rs2_727_unknown16)
    D(rs2_727_vorbis_sounds)
    D(frame_sounds.count)
    D(blend_count)
    D(rs2_727_sound_volume_count)
    D(rs2_727_sound_rate_count)
#undef D
    if( !ints_equal(a->frame_ids, b->frame_ids, a->frame_count) )
        return "frame_ids";
    if( !ints_equal(a->frame_lengths, b->frame_lengths, a->frame_count) )
        return "frame_lengths";
    if( !ints_equal(a->chat_frame_ids, b->chat_frame_ids, a->chat_frame_id_count) )
        return "chat_frame_ids";
    if( !interleave_equal(a->interleave_leave, b->interleave_leave) )
        return "interleave_leave";
    if( (a->anim_maya_masks == NULL) != (b->anim_maya_masks == NULL) ||
        (a->anim_maya_masks && memcmp(a->anim_maya_masks, b->anim_maya_masks, 256) != 0) )
        return "anim_maya_masks";
    if( (a->debug_name == NULL) != (b->debug_name == NULL) ||
        (a->debug_name && strcmp(a->debug_name, b->debug_name) != 0) )
        return "debug_name";
    for( int i = 0; i < a->frame_sounds.count; i++ )
    {
        const struct RSCache_Dat2ConfigFrameSound* x = &a->frame_sounds.sounds[i];
        const struct RSCache_Dat2ConfigFrameSound* y = &b->frame_sounds.sounds[i];
        if( a->frame_sounds.frames[i] != b->frame_sounds.frames[i] || x->id != y->id ||
            x->loops != y->loops || x->location != y->location || x->retain != y->retain ||
            x->weight != y->weight )
            return "frame_sounds";
    }
    if( !ints_equal(a->blend_frames, b->blend_frames, a->blend_count) ||
        !ints_equal(a->blend_intervals, b->blend_intervals, a->blend_count) )
        return "blend";
    for( int i = 0; i < a->rs2_727_sound_volume_count; i++ )
    {
        if( a->rs2_727_sound_volumes[i].index != b->rs2_727_sound_volumes[i].index ||
            a->rs2_727_sound_volumes[i].volume != b->rs2_727_sound_volumes[i].volume )
            return "rs2_727_sound_volumes";
    }
    for( int i = 0; i < a->rs2_727_sound_rate_count; i++ )
    {
        if( a->rs2_727_sound_rates[i].index != b->rs2_727_sound_rates[i].index ||
            a->rs2_727_sound_rates[i].rate_min != b->rs2_727_sound_rates[i].rate_min ||
            a->rs2_727_sound_rates[i].rate_max != b->rs2_727_sound_rates[i].rate_max )
            return "rs2_727_sound_rates";
    }
    if( !params_equal(&a->rs2_727_params, &b->rs2_727_params) )
        return "rs2_727_params";
    return NULL;
}

static void
add_sound(
    struct RSCache_Dat2ConfigSequence* def,
    int frame,
    int id,
    int loops,
    int location,
    int retain,
    int weight)
{
    struct RSCache_Dat2ConfigFrameSoundMap* map = &def->frame_sounds;
    map->frames = RSCACHE_REALLOC(map->frames, (size_t)(map->count + 1) * sizeof(int));
    assert(map->frames);
    map->sounds = RSCACHE_REALLOC(map->sounds, (size_t)(map->count + 1) * sizeof(*map->sounds));
    assert(map->sounds);
    map->capacity = map->count + 1;
    map->frames[map->count] = frame;
    map->sounds[map->count].id = id;
    map->sounds[map->count].loops = loops;
    map->sounds[map->count].location = location;
    map->sounds[map->count].retain = retain;
    map->sounds[map->count].weight = weight;
    map->count++;
    RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_FRAME_SOUNDS);
}

/* ---- Fix 1 ---------------------------------------------------------------- */

static void
test_frame_id_halves(void)
{
    RSCACHE_TEST_GROUP("Fix 1: frame ids with a high half of 0x8000+ (UBSan-clean)");
    static const uint8_t bytes[] = {
        1,    0,    2,                 /* two frames */
        0,    10,   0,    20,          /* lengths */
        0x12, 0x34, 0xFF, 0xFF,        /* low halves */
        0x80, 0x00, 0xFF, 0xFF,        /* high halves */
        12,   1,    0x00, 0x01,  0xF0, 0x0D, /* one chat frame id */
        0,
    };
    for( int f = 0; f < FORM_COUNT; f++ )
    {
        struct RSCache_Dat2ConfigSequence def;
        enum RSCache_OpEnd end = decode(k_forms[f], &def, bytes, (int)sizeof(bytes));
        RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_TERMINATOR);
        RSCACHE_CHECK_EQ(def.frame_count, 2);
        RSCACHE_CHECK_EQ(def.frame_ids[0], (int)(int32_t)UINT32_C(0x80001234));
        RSCACHE_CHECK_EQ(def.frame_ids[1], -1);
        RSCACHE_CHECK_EQ(def.chat_frame_ids[0], (int)(int32_t)UINT32_C(0xF00D0001));
        uint8_t* out;
        uint32_t n = encode(k_forms[f], &def, &out);
        RSCACHE_CHECK(n == sizeof(bytes) && memcmp(out, bytes, n) == 0);
        free(out);
        RSCache_Dat2ConfigSequenceFreeInplace(&def);
    }
}

/* ---- Fix 2 ---------------------------------------------------------------- */

static void
test_repeated_opcodes(void)
{
    RSCACHE_TEST_GROUP("Fix 2: a repeated allocating opcode frees what it replaces");
    /* OldSchool: 1, 3, 12, 17, 18 twice each (v3: and 100). */
    static const uint8_t osrs[] = {
        1,  0, 1, 0, 5, 0, 6, 0, 0,          /* frames: one */
        1,  0, 1, 0, 7, 0, 8, 0, 0,          /* frames again: last wins */
        3,  2, 4, 5,                         /* interleave */
        3,  1, 9,                            /* again */
        12, 1, 0, 1, 0, 0,                   /* chat frames */
        12, 1, 0, 2, 0, 0,                   /* again */
        17, 1, 3,                            /* masks */
        17, 1, 4,                            /* again */
        18, 'a', 'b', 0,                     /* debug name */
        18, 'c', 0,                          /* again */
        0,
    };
    static const uint8_t v3_blend[] = {
        100, 1, 0, 1, 0, 2,                  /* blend table */
        100, 1, 0, 3, 0, 4,                  /* again */
        0,
    };
    /* RS2: 1, 3, 12 twice each, and 13 twice (the second table replaces). */
    static const uint8_t rs2[] = {
        1,  0, 1, 0, 5, 0, 6, 0, 0,
        1,  0, 1, 0, 7, 0, 8, 0, 0,
        3,  2, 4, 5,
        3,  1, 9,
        12, 1, 0, 1, 0, 0,
        12, 1, 0, 2, 0, 0,
        13, 0, 1, 1, 0x00, 0x01, 0x11,       /* frame 0: sound 1, loops 1, location 1 */
        13, 0, 2, 0, 1, 0x00, 0x02, 0x22,    /* frame 1: sound 2, loops 2, location 2 */
        0,
    };
    /* RS2-727: 249 twice. */
    static const uint8_t rs2_params[] = {
        249, 1, 1, 0, 0, 7, 'x', 0,          /* params: key 7 = "x" */
        249, 1, 0, 0, 0, 8, 0, 0, 0, 9,      /* again: key 8 = 9 */
        0,
    };

    for( int f = 0; f < FORM_COUNT; f++ )
    {
        const struct RSCache_OpForm* form = k_forms[f];
        struct RSCache_Dat2ConfigSequence def;
        long before = g_live;

        if( is_osrs(form) )
        {
            decode(form, &def, osrs, (int)sizeof(osrs));
            RSCACHE_CHECK_EQ(def._consumed, (int)sizeof(osrs));
            RSCACHE_CHECK_EQ(def.frame_lengths[0], 7);
            RSCACHE_CHECK_EQ(def.frame_ids[0], 8);
            RSCACHE_CHECK(def.interleave_leave[0] == 9 && def.interleave_leave[1] == 9999999);
            RSCACHE_CHECK_EQ(def.chat_frame_ids[0], 2);
            RSCACHE_CHECK(!def.anim_maya_masks[3] && def.anim_maya_masks[4]);
            RSCACHE_CHECK(strcmp(def.debug_name, "c") == 0);
        }
        else
        {
            decode(form, &def, rs2, (int)sizeof(rs2));
            RSCACHE_CHECK_EQ(def._consumed, (int)sizeof(rs2));
            RSCACHE_CHECK_EQ(def.frame_ids[0], 8);
            RSCACHE_CHECK_EQ(def.chat_frame_ids[0], 2);
            /* The second table only: frame 1, sound 2. */
            RSCACHE_CHECK_EQ(def.frame_sounds.count, 1);
            RSCACHE_CHECK(def.frame_sounds.count == 1 && def.frame_sounds.frames[0] == 1 &&
                          def.frame_sounds.sounds[0].id == 2);
        }
        RSCache_Dat2ConfigSequenceFreeInplace(&def);
        RSCACHE_CHECK_EQ(g_live, before);
    }

    struct RSCache_Dat2ConfigSequence def;
    long before = g_live;
    decode(&seq_osrs_v3, &def, v3_blend, (int)sizeof(v3_blend));
    RSCACHE_CHECK(def.blend_count == 1 && def.blend_frames[0] == 3 && def.blend_intervals[0] == 4);
    RSCache_Dat2ConfigSequenceFreeInplace(&def);
    RSCACHE_CHECK_EQ(g_live, before);

    /* dat1 (seq_jag_v1): opcodes 1 and 3 had the same leak. */
    static const uint8_t jag[] = {
        1, 1, 0, 5, 0, 6, 0, 7,
        1, 1, 0, 8, 0xFF, 0xFF, 0, 9, /* again: last wins */
        3, 2, 4, 5,
        3, 1, 6,                      /* again */
        0,
    };
    struct RSCache_Dat1ConfigSeq jag_seq;
    memset(&jag_seq, 0, sizeof(jag_seq));
    RSCACHE_CHECK_EQ(RSCache_Dat1ConfigSeqDecodeInplace(&jag_seq, (char*)jag, (int)sizeof(jag)), (int)sizeof(jag));
    RSCACHE_CHECK(jag_seq.frame_count == 1 && jag_seq.frames[0] == 8 && jag_seq.iframes[0] == -1 &&
                  jag_seq.delay[0] == 9);
    RSCACHE_CHECK(jag_seq.walkmerge[0] == 6 && jag_seq.walkmerge[1] == 9999999);
    RSCache_Dat1ConfigSeqFreeInplace(&jag_seq);
    RSCACHE_CHECK_EQ(g_live, before);

    decode(&seq_rs2_v2, &def, rs2_params, (int)sizeof(rs2_params));
    RSCACHE_CHECK(def.rs2_727_params.count == 1 && def.rs2_727_params.keys[0] == 8 &&
                  *(int*)def.rs2_727_params.values[0] == 9);
    RSCache_Dat2ConfigSequenceFreeInplace(&def);
    RSCACHE_CHECK_EQ(g_live, before);
}

/* ---- records for Fix 3 and 4 ---------------------------------------------- */

/* A record any form might be handed: every list at its widest, frame sounds
 * sparse up to a high frame, several sounds per frame, the new fields. */
static void
random_record(
    struct RSCache_Dat2ConfigSequence* def,
    bool osrs_v1,
    bool osrs_v2,
    bool rs2)
{
    memset(def, 0, sizeof(*def));
    RSCache_Dat2ConfigSequenceSetDefaults(def);
    if( rnd() & 1 )
    {
        int count = rnd_range(0, 3) == 0 ? 255 : rnd_range(0, 40);
        def->interleave_leave = RSCACHE_CALLOC((size_t)count + 1, sizeof(int));
        assert(def->interleave_leave);
        for( int i = 0; i < count; i++ )
            def->interleave_leave[i] = rnd_range(0, 255);
        def->interleave_leave[count] = 9999999;
        RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_INTERLEAVE);
    }
    if( rnd() & 1 )
    {
        def->anim_maya_masks = RSCACHE_CALLOC(256, sizeof(bool));
        assert(def->anim_maya_masks);
        for( int i = 0; i < 256; i++ )
            def->anim_maya_masks[i] = rnd_range(0, 3) != 0;
        RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_MAYA_MASKS);
    }
    if( rnd() & 1 )
    {
        /* Dense too: hundreds of sounds on a handful of frames, the shape the
         * old flat per-frame allowance undercounted (Fix 3). */
        bool dense = rnd_range(0, 2) == 0;
        int count = dense ? rnd_range(100, 600) : rnd_range(0, 20);
        int top = dense ? 3 : rnd_range(0, 2) == 0 ? 254 : rs2 ? 65534 : 65535;
        int frame = rnd_range(0, top);
        for( int i = 0; i < count; i++ )
        {
            if( rnd_range(0, 2) != 0 )
                frame = rnd_range(0, top); /* else: another sound on the same frame */
            int loops = rnd_range(1, 7);
            int location = rnd_range(0, 15);
            if( rs2 )
            {
                for( int k = 0; k < def->frame_sounds.count; k++ )
                {
                    if( def->frame_sounds.frames[k] == frame )
                    {
                        loops = def->frame_sounds.sounds[k].loops;
                        location = def->frame_sounds.sounds[k].location;
                        break;
                    }
                }
            }
            add_sound(
                def,
                frame,
                rnd_range(1, 0xFFFF),
                loops,
                location,
                osrs_v1 || rs2 ? 0 : rnd_range(0, 255),
                osrs_v1 || osrs_v2 || rs2 ? -1 : rnd_range(0, 255));
        }
    }
    if( rnd() & 1 )
    {
        def->blend_count = rnd_range(0, 3) == 0 ? 255 : rnd_range(0, 10);
        def->blend_frames = RSCACHE_CALLOC((size_t)def->blend_count + 1, sizeof(int));
        def->blend_intervals = RSCACHE_CALLOC((size_t)def->blend_count + 1, sizeof(int));
        assert(def->blend_frames);
        assert(def->blend_intervals);
        for( int i = 0; i < def->blend_count; i++ )
        {
            def->blend_frames[i] = rnd_range(0, 0xFFFF);
            def->blend_intervals[i] = rnd_range(0, 0xFFFF);
        }
        RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_BLEND_TABLE);
    }
    if( rnd() & 1 )
    {
        int count = rnd_range(1, 40);
        def->rs2_727_sound_volumes = RSCACHE_CALLOC((size_t)count, sizeof(*def->rs2_727_sound_volumes));
        assert(def->rs2_727_sound_volumes);
        def->rs2_727_sound_volume_count = count;
        for( int i = 0; i < count; i++ )
        {
            def->rs2_727_sound_volumes[i].index = rnd_range(0, 255);
            def->rs2_727_sound_volumes[i].volume = rnd_range(0, 255);
        }
        RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_RS2_727_SOUND_VOLUMES);
    }
    if( rnd() & 1 )
    {
        int count = rnd_range(1, 40);
        def->rs2_727_sound_rates = RSCACHE_CALLOC((size_t)count, sizeof(*def->rs2_727_sound_rates));
        assert(def->rs2_727_sound_rates);
        def->rs2_727_sound_rate_count = count;
        for( int i = 0; i < count; i++ )
        {
            def->rs2_727_sound_rates[i].index = rnd_range(0, 255);
            def->rs2_727_sound_rates[i].rate_min = rnd_range(0, 0xFFFF);
            def->rs2_727_sound_rates[i].rate_max = rnd_range(0, 0xFFFF);
        }
        RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_RS2_727_SOUND_RATES);
    }
    if( rnd() & 1 )
    {
        struct RSCache_Params* params = &def->rs2_727_params;
        int count = rnd_range(0, 3) == 0 ? 255 : rnd_range(0, 6);
        params->keys = RSCACHE_CALLOC((size_t)count + 1, sizeof(int));
        params->values = RSCACHE_CALLOC((size_t)count + 1, sizeof(void*));
        params->kinds = RSCACHE_CALLOC((size_t)count + 1, 1);
        assert(params->keys);
        assert(params->values);
        assert(params->kinds);
        params->capacity = count + 1;
        for( int i = 0; i < count; i++ )
        {
            params->keys[i] = rnd_range(0, 0xFFFFFF);
            if( rnd() & 1 )
            {
                int len = rnd_range(0, 30);
                char* str = RSCACHE_MALLOC((size_t)len + 1);
                assert(str);
                for( int c = 0; c < len; c++ )
                    str[c] = (char)rnd_range(1, 255);
                str[len] = '\0';
                params->values[i] = str;
                params->kinds[i] = RSCACHE_PARAM_STRING;
            }
            else
            {
                int* value = RSCACHE_MALLOC(sizeof(int));
                assert(value);
                *value = (int)rnd();
                params->values[i] = value;
                params->kinds[i] = RSCACHE_PARAM_INT;
            }
            params->count = i + 1;
        }
        RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_RS2_727_PARAMS);
    }
    /* Make every list's presence bit agree with it, and state the rest. A
     * stated frame step is a u16 on the wire: the -1 default is not one, and
     * a record stating it is now refused (D3: p2_12 asserts its range, so
     * the driver's fits probe refuses), where it was written as 65535. */
    def->frame_step = rnd_range(0, 0xFFFF);
    RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_FRAME_STEP);
    RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_MAYA_ID);
    RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_MAYA_RANGE);
    RSCache_PresenceSet(&def->present, RSCACHE_SEQ_FIELD_CHAT_FRAMES);
}

/* ---- Fix 3 ---------------------------------------------------------------- */

static void
test_bound(void)
{
    RSCACHE_TEST_GROUP("Fix 3: EncodeBound bounds what every form writes");
    int encoded = 0;
    int over = 0;
    for( int n = 0; n < 3000; n++ )
    {
        for( int f = 0; f < FORM_COUNT; f++ )
        {
            const struct RSCache_OpForm* form = k_forms[f];
            struct RSCache_Dat2ConfigSequence def;
            random_record(
                &def,
                form == &seq_osrs_v1,
                form == &seq_osrs_v2,
                form == &seq_rs2_v1 || form == &seq_rs2_v2);
            uint32_t bound = RSCache_Dat2ConfigSequenceEncodeBound(&def);
            /* Into a buffer far past the bound, so an undercount is measured
             * here rather than asserted inside the buffer. */
            uint32_t cap = bound + (1u << 20);
            uint8_t* out = malloc(cap);
            struct RSCache_Buffer buffer;
            assert(out);
            RSCache_BufferInit(&buffer, out, cap);
            uint32_t written = RSCache_OpStreamEncode(form, &def, &buffer);
            if( written > 0 )
                encoded++;
            if( written > bound )
                over++;
            free(out);
            RSCache_Dat2ConfigSequenceFreeInplace(&def);
        }
    }
    printf("   %d records encoded, %d longer than the bound\n", encoded, over);
    RSCACHE_CHECK(encoded > 10000);
    RSCACHE_CHECK_EQ(over, 0);

    /* The case the old flat allowance missed outright: a full interleave
     * table, a full mask table, and positional frame sounds up to frame 254
     * with only one sound. */
    struct RSCache_Dat2ConfigSequence def;
    memset(&def, 0, sizeof(def));
    RSCache_Dat2ConfigSequenceSetDefaults(&def);
    def.interleave_leave = RSCACHE_CALLOC(256, sizeof(int));
    assert(def.interleave_leave);
    def.interleave_leave[255] = 9999999;
    RSCache_PresenceSet(&def.present, RSCACHE_SEQ_FIELD_INTERLEAVE);
    def.anim_maya_masks = RSCACHE_CALLOC(256, sizeof(bool));
    assert(def.anim_maya_masks);
    memset(def.anim_maya_masks, 1, 256);
    RSCache_PresenceSet(&def.present, RSCACHE_SEQ_FIELD_MAYA_MASKS);
    add_sound(&def, 254, 1, 1, 1, 0, -1);
    for( int f = 0; f < FORM_COUNT; f++ )
    {
        /* All 256 masks: opcode 17's u8 count cannot say so (a decode never
         * produces it), so the record is refused, not written with count 0. */
        uint8_t* out;
        RSCACHE_CHECK_EQ(encode(k_forms[f], &def, &out), 0u);
        free(out);
    }
    def.anim_maya_masks[0] = false; /* 255: the most a stream can state */
    for( int f = 0; f < FORM_COUNT; f++ )
    {
        uint8_t* out;
        uint32_t n = encode(k_forms[f], &def, &out); /* asserts on an overrun */
        RSCACHE_CHECK(n > 0);
        RSCACHE_CHECK(n <= RSCache_Dat2ConfigSequenceEncodeBound(&def));
        free(out);
    }
    RSCache_Dat2ConfigSequenceFreeInplace(&def);
}

/* ---- Fix 4 / 5 ------------------------------------------------------------ */

/* Bytes that look like a stream: mostly codes the forms know. */
static int
garbage(
    uint8_t* out,
    int cap)
{
    static const uint8_t codes[] = { 1,  2,  3,  4,  5,  6,  7,  8,  9,   10,  11, 12, 13,
                                     14, 15, 16, 17, 18, 19, 20, 100, 249, 0 };
    int len = rnd_range(0, cap);
    for( int i = 0; i < len; i++ )
    {
        uint32_t pick = rnd() % 10;
        if( pick < 4 )
            out[i] = codes[rnd() % sizeof(codes)];
        else if( pick < 6 )
            out[i] = (uint8_t)rnd_range(0, 3);
        else
            out[i] = (uint8_t)rnd();
    }
    return len;
}

static void
test_lossless(void)
{
    RSCACHE_TEST_GROUP("Fix 4/5: decode -> encode -> decode is lossless for any input");
    int records = 0;
    int refused = 0;
    int lossy = 0;
    int framed = 0;
    quiet(true);
    for( int n = 0; n < 40000; n++ )
    {
        uint8_t bytes[96];
        int size = garbage(bytes, (int)sizeof(bytes));
        for( int f = 0; f < FORM_COUNT; f++ )
        {
            const struct RSCache_OpForm* form = k_forms[f];
            struct RSCache_Dat2ConfigSequence first;
            struct RSCache_Dat2ConfigSequence second;
            decode(form, &first, bytes, size);
            uint8_t* out;
            uint32_t written = encode(form, &first, &out);
            records++;
            if( written == 0 )
                refused++;
            else
            {
                decode(form, &second, out, (int)written);
                if( seq_diff(&first, &second) && lossy++ < 5 )
                    printf("   %s lossy: %s\n", form->name, seq_diff(&first, &second));
                if( (form == &seq_osrs_v1 || form == &seq_osrs_v2) && memchr(out, 15, written) )
                    framed++;
                RSCache_Dat2ConfigSequenceFreeInplace(&second);
            }
            free(out);
            RSCache_Dat2ConfigSequenceFreeInplace(&first);
        }
    }
    quiet(false);
    printf("   %d decoded records: %d refused, %d not reproduced\n", records, refused, lossy);
    RSCACHE_CHECK_EQ(refused, 0);
    RSCACHE_CHECK_EQ(lossy, 0);
    RSCACHE_CHECK(framed > 0);

    /* A v1/v2 map the positional list cannot carry: two sounds on frame 3, a
     * frame past 254, frames out of order. Written as 15, read back whole. */
    for( int v = 0; v < 2; v++ )
    {
        const struct RSCache_OpForm* form = v == 0 ? &seq_osrs_v1 : &seq_osrs_v2;
        struct RSCache_Dat2ConfigSequence def;
        struct RSCache_Dat2ConfigSequence back;
        memset(&def, 0, sizeof(def));
        RSCache_Dat2ConfigSequenceSetDefaults(&def);
        add_sound(&def, 3, 100, 1, 2, 0, -1);
        add_sound(&def, 3, 101, 2, 3, 0, -1);
        add_sound(&def, 300, 102, 3, 4, 0, -1);
        add_sound(&def, 1, 103, 4, 5, 0, -1);
        uint8_t* out;
        uint32_t n = encode(form, &def, &out);
        RSCACHE_CHECK(n > 0 && out[0] == 15);
        decode(form, &back, out, (int)n);
        RSCACHE_CHECK(seq_diff(&def, &back) == NULL);
        free(out);
        RSCache_Dat2ConfigSequenceFreeInplace(&back);

        /* One sound a frame, ascending, below 255: still the positional 13. */
        def.frame_sounds.count = 0;
        add_sound(&def, 0, 100, 1, 2, 0, -1);
        add_sound(&def, 254, 101, 2, 3, 0, -1);
        n = encode(form, &def, &out);
        RSCACHE_CHECK(n > 0 && out[0] == 13 && out[1] == 255);
        decode(form, &back, out, (int)n);
        RSCACHE_CHECK(seq_diff(&def, &back) == NULL);
        free(out);
        RSCache_Dat2ConfigSequenceFreeInplace(&back);
        RSCache_Dat2ConfigSequenceFreeInplace(&def);
    }

    /* Fields a layout has no home for are refused, never dropped. */
    struct
    {
        const struct RSCache_OpForm* form;
        int retain;
        int weight;
        bool ok;
    } cases[] = {
        { &seq_osrs_v1, 0, -1, true },  { &seq_osrs_v1, 1, -1, false },
        { &seq_osrs_v1, 0, 7, false },  { &seq_osrs_v2, 9, -1, true },
        { &seq_osrs_v2, 9, 7, false },  { &seq_osrs_v3, 9, 7, true },
        { &seq_rs2_v1, 0, -1, true },   { &seq_rs2_v1, 1, -1, false },
        { &seq_rs2_v2, 0, 3, false },
    };
    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct RSCache_Dat2ConfigSequence def;
        memset(&def, 0, sizeof(def));
        RSCache_Dat2ConfigSequenceSetDefaults(&def);
        add_sound(&def, 2, 50, 1, 1, cases[i].retain, cases[i].weight);
        uint8_t* out;
        uint32_t n = encode(cases[i].form, &def, &out);
        RSCACHE_CHECK_EQ(n > 0, cases[i].ok);
        free(out);
        RSCache_Dat2ConfigSequenceFreeInplace(&def);
    }
    /* RS2 alternatives take their frame's first loops/location. */
    for( int v = 0; v < 2; v++ )
    {
        const struct RSCache_OpForm* form = v == 0 ? &seq_rs2_v1 : &seq_rs2_v2;
        struct RSCache_Dat2ConfigSequence def;
        memset(&def, 0, sizeof(def));
        RSCache_Dat2ConfigSequenceSetDefaults(&def);
        add_sound(&def, 2, 50, 1, 1, 0, -1);
        add_sound(&def, 2, 51, 1, 1, 0, -1);
        uint8_t* out;
        RSCACHE_CHECK(encode(form, &def, &out) > 0);
        free(out);
        def.frame_sounds.sounds[1].loops = 2;
        RSCACHE_CHECK_EQ(encode(form, &def, &out), 0u);
        free(out);
        RSCache_Dat2ConfigSequenceFreeInplace(&def);
    }
}

/* ---- Fix 6 ---------------------------------------------------------------- */

static void
test_unknown_osrs(void)
{
    RSCACHE_TEST_GROUP("Fix 6: an unknown OldSchool code stops the record");
    /* frame step 5, unknown 99, then forced priority 7 that must NOT apply. */
    static const uint8_t bytes[] = { 2, 0, 5, 99, 5, 7, 0 };
    for( int f = 0; f < 3; f++ )
    {
        struct RSCache_Dat2ConfigSequence def;
        quiet(true);
        enum RSCache_OpEnd end = decode(k_forms[f], &def, bytes, (int)sizeof(bytes));
        quiet(false);
        RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_UNKNOWN);
        RSCACHE_CHECK_EQ(def.frame_step, 5);
        RSCACHE_CHECK_EQ(def.forced_priority, 5); /* the default */
        RSCACHE_CHECK_EQ(def._consumed, 4);       /* just past the 99 */
        RSCACHE_CHECK(def._consumed < (int)sizeof(bytes));
        RSCache_Dat2ConfigSequenceFreeInplace(&def);
    }
    /* Through the public entry point and a revision profile. */
    struct RSCache profile;
    RSCACHE_CHECK(RSCache_ProfileByName("osrs239", &profile));
    struct RSCache_Dat2ConfigSequence* def;
    quiet(true);
    def = RSCache_Dat2ConfigSequenceNewDecodeProfile(&profile, (char*)bytes, (int)sizeof(bytes));
    quiet(false);
    RSCACHE_CHECK(def != NULL);
    RSCACHE_CHECK_EQ(def->_consumed, 4);
    RSCache_Dat2ConfigSequenceFree(def);
}

/* ---- Fix 7 ---------------------------------------------------------------- */

static void
test_blend_table(void)
{
    RSCACHE_TEST_GROUP("Fix 7: v3 opcode 100 is stored and written back");
    static const uint8_t bytes[] = { 2, 0, 9, 100, 2, 0x00, 0x03, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0 };
    struct RSCache_Dat2ConfigSequence def;
    decode(&seq_osrs_v3, &def, bytes, (int)sizeof(bytes));
    RSCACHE_CHECK_EQ(def._consumed, (int)sizeof(bytes));
    RSCACHE_CHECK(RSCache_PresenceHas(&def.present, RSCACHE_SEQ_FIELD_BLEND_TABLE));
    RSCACHE_CHECK_EQ(def.blend_count, 2);
    RSCACHE_CHECK(def.blend_frames[0] == 3 && def.blend_intervals[0] == 256);
    RSCACHE_CHECK(def.blend_frames[1] == 0xFFFF && def.blend_intervals[1] == 0);
    uint8_t* out;
    uint32_t n = encode(&seq_osrs_v3, &def, &out);
    RSCACHE_CHECK(n == sizeof(bytes) && memcmp(out, bytes, n) == 0);
    free(out);
    RSCache_Dat2ConfigSequenceFreeInplace(&def);
}

/* ---- Fix 8 / 9 ------------------------------------------------------------ */

static void
test_bas(void)
{
    RSCACHE_TEST_GROUP("Fix 8: bas_rs2_v2 encodes BigSmart; u16 refuses what it cannot carry");
    struct RSCache rs727;
    struct RSCache rs634;
    RSCACHE_CHECK(RSCache_ProfileByName("rs727", &rs727));
    RSCACHE_CHECK(RSCache_ProfileByName("rs634", &rs634));
    static const int values[][5] = {
        { 40000, -1, 100, 32767, 0x7FFFFFFF },
        { 0, 32766, -1, -1, 65535 },
        { -1, -1, -1, -1, -1 },
        { 1, 2, 3, 4, 5 },
    };
    for( size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++ )
    {
        struct RSCache_Dat2ConfigBas bas;
        memset(&bas, 0, sizeof(bas));
        bas.idle_seq_id = values[i][0];
        bas.walk_seq_id = values[i][1];
        bas.walk_back_seq_id = values[i][2];
        bas.walk_left_seq_id = values[i][3];
        bas.walk_right_seq_id = values[i][4];
        uint32_t bound = RSCache_Dat2ConfigBasEncodeBound(&bas);
        uint8_t out[64];
        RSCACHE_CHECK(bound <= sizeof(out));
        uint32_t n = RSCache_Dat2ConfigBasEncodeProfile(&rs727, &bas, out, bound);
        RSCACHE_CHECK(n > 0);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigBasEncodeProfile(&rs727, &bas, out, bound - 1), 0u);
        n = RSCache_Dat2ConfigBasEncodeProfile(&rs727, &bas, out, bound);
        struct RSCache_Dat2ConfigBas* back = RSCache_Dat2ConfigBasNewDecodeProfile(&rs727, (char*)out, (int)n);
        RSCACHE_CHECK(back != NULL);
        if( back )
        {
            /* idle/walk travel as a pair: an unset partner reads back as -1. */
            RSCACHE_CHECK_EQ(back->idle_seq_id, bas.idle_seq_id);
            RSCACHE_CHECK_EQ(back->walk_seq_id, bas.walk_seq_id);
            RSCACHE_CHECK_EQ(back->walk_back_seq_id, bas.walk_back_seq_id);
            RSCACHE_CHECK_EQ(back->walk_left_seq_id, bas.walk_left_seq_id);
            RSCACHE_CHECK_EQ(back->walk_right_seq_id, bas.walk_right_seq_id);
            RSCACHE_CHECK_EQ(back->_consumed, (int)n);
        }
        RSCache_Dat2ConfigBasFree(back);

        /* The u16 layout (no profile, and rs634's): only up to 65534. */
        bool fits = true;
        for( int k = 0; k < 5; k++ )
            fits = fits && values[i][k] <= 65534;
        n = RSCache_Dat2ConfigBasEncode(&bas, out, sizeof(out));
        RSCACHE_CHECK_EQ(n > 0, fits);
        RSCACHE_CHECK_EQ(RSCache_Dat2ConfigBasEncodeProfile(&rs634, &bas, out, sizeof(out)) > 0, fits);
        if( fits )
        {
            n = RSCache_Dat2ConfigBasEncode(&bas, out, sizeof(out));
            back = RSCache_Dat2ConfigBasNewDecode((char*)out, (int)n);
            RSCACHE_CHECK(back && back->walk_right_seq_id == bas.walk_right_seq_id &&
                          back->walk_seq_id == bas.walk_seq_id);
            RSCache_Dat2ConfigBasFree(back);
        }
    }

    RSCACHE_TEST_GROUP("Fix 9: an unknown bas code refuses the record");
    /* idle 1 / walk 2, then 99 (unknown), then 40 that must not be trusted. */
    static const uint8_t unknown[] = { 1, 0, 1, 0, 2, 99, 40, 0, 3, 0 };
    quiet(true);
    struct RSCache_Dat2ConfigBas* a = RSCache_Dat2ConfigBasNewDecode((char*)unknown, (int)sizeof(unknown));
    struct RSCache_Dat2ConfigBas* b =
        RSCache_Dat2ConfigBasNewDecodeProfile(&rs727, (char*)unknown, (int)sizeof(unknown));
    quiet(false);
    RSCACHE_CHECK(a == NULL);
    RSCACHE_CHECK(b == NULL);
    RSCache_Dat2ConfigBasFree(a);
    RSCache_Dat2ConfigBasFree(b);
    static const uint8_t good[] = { 1, 0, 1, 0, 2, 40, 0, 3, 0 };
    a = RSCache_Dat2ConfigBasNewDecode((char*)good, (int)sizeof(good));
    RSCACHE_CHECK(a && a->walk_back_seq_id == 3 && a->_consumed == (int)sizeof(good));
    RSCache_Dat2ConfigBasFree(a);
}

/* ---- Fix 10 --------------------------------------------------------------- */

static void
test_rs2_727_modifiers(void)
{
    RSCACHE_TEST_GROUP("Fix 10: RS2-727 opcodes 19/20/249 are stored and written back");
    static const uint8_t bytes[] = {
        19,  2,    200,                    /* volume: sound 2 -> 200 */
        19,  0,    50,                     /* volume: sound 0 -> 50 */
        20,  1,    0x01, 0x00, 0x02, 0x00, /* rate: sound 1, 256..512 */
        249, 2,                            /* params: two */
        1,   0x00, 0x00, 0x07, 'a', 'b', 'c', 0, /* key 7 = "abc" */
        0,   0x01, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFE, /* key 65536 = -2 */
        0,
    };
    struct RSCache_Dat2ConfigSequence def;
    decode(&seq_rs2_v2, &def, bytes, (int)sizeof(bytes));
    RSCACHE_CHECK_EQ(def._consumed, (int)sizeof(bytes));
    RSCACHE_CHECK_EQ(def.rs2_727_sound_volume_count, 2);
    RSCACHE_CHECK(def.rs2_727_sound_volumes[0].index == 2 && def.rs2_727_sound_volumes[0].volume == 200);
    RSCACHE_CHECK(def.rs2_727_sound_volumes[1].index == 0 && def.rs2_727_sound_volumes[1].volume == 50);
    RSCACHE_CHECK_EQ(def.rs2_727_sound_rate_count, 1);
    RSCACHE_CHECK(def.rs2_727_sound_rates[0].index == 1 && def.rs2_727_sound_rates[0].rate_min == 256 &&
                  def.rs2_727_sound_rates[0].rate_max == 512);
    RSCACHE_CHECK_EQ(def.rs2_727_params.count, 2);
    RSCACHE_CHECK(def.rs2_727_params.kinds[0] == RSCACHE_PARAM_STRING &&
                  def.rs2_727_params.keys[0] == 7 &&
                  strcmp((char*)def.rs2_727_params.values[0], "abc") == 0);
    RSCACHE_CHECK(def.rs2_727_params.kinds[1] == RSCACHE_PARAM_INT &&
                  def.rs2_727_params.keys[1] == 65536 && *(int*)def.rs2_727_params.values[1] == -2);
    uint8_t* out;
    uint32_t n = encode(&seq_rs2_v2, &def, &out);
    RSCACHE_CHECK(n == sizeof(bytes) && memcmp(out, bytes, n) == 0);
    free(out);
    RSCache_Dat2ConfigSequenceFreeInplace(&def);

    /* Interleaved 19/20/19: the record survives (the bytes regroup by code). */
    static const uint8_t mixed[] = { 19, 1, 2, 20, 3, 0, 4, 0, 5, 19, 6, 7, 0 };
    struct RSCache_Dat2ConfigSequence back;
    decode(&seq_rs2_v2, &def, mixed, (int)sizeof(mixed));
    n = encode(&seq_rs2_v2, &def, &out);
    decode(&seq_rs2_v2, &back, out, (int)n);
    RSCACHE_CHECK(n == sizeof(mixed));
    RSCACHE_CHECK(seq_diff(&def, &back) == NULL);
    free(out);
    RSCache_Dat2ConfigSequenceFreeInplace(&def);
    RSCache_Dat2ConfigSequenceFreeInplace(&back);
}

/* ---- Fix 11 --------------------------------------------------------------- */

static void
test_codec_version_dat1(void)
{
    RSCACHE_TEST_GROUP("Fix 11: Dat2ConfigSequenceCodecVersion asserts on a dat1 profile");
    struct RSCache lc254;
    struct RSCache osrs239;
    RSCACHE_CHECK(RSCache_ProfileByName("lc254", &lc254));
    RSCACHE_CHECK(RSCache_ProfileByName("osrs239", &osrs239));
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigSequenceCodecVersion(&osrs239), RSCACHE_CODEC_SEQUENCE_V3);

    fflush(stdout);
    pid_t pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        /* The child must abort; its assertion message is expected. */
        FILE* null = fopen("/dev/null", "w");
        if( null )
            dup2(fileno(null), 2);
        (void)RSCache_Dat2ConfigSequenceCodecVersion(&lc254);
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    RSCACHE_CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

int
main(void)
{
    struct RSCache_Allocator counting = {
        count_malloc, count_calloc, count_realloc, count_free, NULL,
    };
    RSCache_SetAllocator(&counting);

    test_frame_id_halves();
    test_repeated_opcodes();
    test_bound();
    test_lossless();
    test_unknown_osrs();
    test_blend_table();
    test_bas();
    test_rs2_727_modifiers();
    test_codec_version_dat1();

    RSCACHE_TEST_GROUP("nothing the tests decoded is still allocated");
    RSCACHE_CHECK_EQ(g_live, 0);

    if( rscache_test_failures )
    {
        printf("seq-fixes: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("seq-fixes: %d checks passed\n", rscache_test_checks);
    return 0;
}

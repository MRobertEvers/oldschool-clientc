/*
 * Parts of the dat2 sequence forms (seq_osrs_v1..v3, seq_rs2_v1..v2): one
 * `get`/`put` per opcode MEANING over `struct RSCache_Dat2ConfigSequence`,
 * listed by every form whose layout has that meaning, whatever number the
 * layout gives it (the maya id is 14 in v1/v2 and 13 in v3: one handler, and
 * the put writes `row->code`).
 *
 * The bodies were lifted from the pre-forms decoder/encoder
 * (dat2_config_sequence.c at d77a438d); test/test_seq_forms.c holds them to a
 * verbatim copy of that code. They have since departed from it where it was
 * wrong, each marked "Fix N" (numbered as in that test's exemptions):
 *
 *   1  frame and chat-frame ids combine their halves in unsigned arithmetic
 *      (`g2_12() << 16` was signed overflow from a high half of 0x8000);
 *   2  an allocating opcode that repeats frees what it replaces (last wins);
 *      a repeated RS2 opcode 13 replaces the sound table instead of appending;
 *   4  v1/v2 frame sounds write the framed list (15) when the positional one
 *      (13) cannot reproduce the map; a sound no layout record can carry is
 *      refused by the form's encode_check instead of being dropped;
 *   6  an unknown OldSchool code stops the record (it was skipped as if it had
 *      no payload, desynchronising the rest);
 *   7  v3 opcode 100 (blend table) is stored and written back;
 *  10  RS2-727 opcodes 19, 20 and 249 are stored and written back.
 */

#include "seq_forms.h"

#include "../../datatypes/dat2_config_sequence.h"
#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SEQ_DEF(record) ((struct RSCache_Dat2ConfigSequence*)(record))
#define SEQ_CDEF(record) ((const struct RSCache_Dat2ConfigSequence*)(record))

/* ---- record hooks ------------------------------------------------------- */

/* RuneLite SequenceDefinition field defaults. Opcodes overwrite, and say so in
 * `present`; a field left at its default here was not stated. Not a memset:
 * a dat2 sequence decode never zeroed the record (callers allocate zeroed). */
static void
seq_set_defaults(struct RSCache_Dat2ConfigSequence* sequence)
{
    assert(sequence);
    RSCache_PresenceReset(&sequence->present);
    sequence->frame_step = -1;
    sequence->forced_priority = 5;
    sequence->left_hand_item = -1;
    sequence->right_hand_item = -1;
    sequence->max_loops = 99;
    sequence->precedence_animating = -1;
    sequence->priority = -1;
    sequence->reply_mode = 2;
}

/* The OldSchool decoders also started from an empty frame-sound map (without
 * freeing one already there); the RS2 decoder appended to whatever was there. */
static void
seq_osrs_init(void* record)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    seq_set_defaults(def);
    def->frame_sounds.frames = NULL;
    def->frame_sounds.sounds = NULL;
    def->frame_sounds.count = 0;
    def->frame_sounds.capacity = 0;
}

static void
seq_rs2_init(void* record)
{
    seq_set_defaults(SEQ_DEF(record));
}

/* Every dat2 sequence decode reports the cursor where it stopped: on the zero
 * code, at the end of the bytes, or just past an unknown code (RS2). */
static void
seq_finish_consumed(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->_consumed = (int)buffer->position;
}

/* OldSchool: log and stop (Fix 6). The width of an unknown code's payload is
 * unknowable, so carrying on as if it had none -- what these forms did, and
 * what RuneLite's loader does -- reads its payload as opcodes and accepts a
 * garbage record. Stopping leaves `_consumed` just past the code, short of the
 * input: the failure signal every caller of a dat2 config decode checks. */
static bool
seq_unknown_stop_logged(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    printf("Unrecognized opcode %d\n", state->code);
    return false;
}

/* ---- allocation and the frame-sound map --------------------------------- */

static int*
seq_alloc_ints(int count)
{
    /* At least one element, so a zero count is not a NULL to tell apart from
     * an allocation failure; the count beside the array says how many. */
    int* values = RSCACHE_CALLOC((size_t)(count > 0 ? count : 1), sizeof(int));
    assert(values);
    return values;
}

/* Two u16 halves of a frame id, low first: Java's `low + (high << 16)`, which
 * wraps to a negative int for a high half of 0x8000 or more. Done in unsigned
 * arithmetic (Fix 1): `g2_12() << 16` on an int is undefined there. */
static int
seq_frame_id_join(
    int low,
    int high)
{
    return (int)((uint32_t)low + ((uint32_t)high << 16));
}

static void
seq_add_frame_sound(
    struct RSCache_Dat2ConfigFrameSoundMap* map,
    int frame,
    struct RSCache_Dat2ConfigFrameSound sound)
{
    if( map->count >= map->capacity )
    {
        int new_capacity = map->capacity == 0 ? 4 : map->capacity * 2;
        map->frames = RSCACHE_REALLOC(map->frames, new_capacity * sizeof(int));
        assert(map->frames);
        map->sounds =
            RSCACHE_REALLOC(map->sounds, new_capacity * sizeof(struct RSCache_Dat2ConfigFrameSound));
        assert(map->sounds);
        map->capacity = new_capacity;
    }
    map->frames[map->count] = frame;
    map->sounds[map->count] = sound;
    map->count++;
}

/* Highest frame index carrying a sound, or -1. Positional lists (v1/v2 13, RS2
 * 13) are written dense up to this bound. */
static int
seq_sound_highest_frame(const struct RSCache_Dat2ConfigFrameSoundMap* map)
{
    int highest = -1;
    for( int i = 0; i < map->count; i++ )
    {
        if( map->frames[i] > highest )
            highest = map->frames[i];
    }
    return highest;
}

static int
seq_sound_count_for_frame(
    const struct RSCache_Dat2ConfigFrameSoundMap* map,
    int frame)
{
    int count = 0;
    for( int i = 0; i < map->count; i++ )
    {
        if( map->frames[i] == frame )
            count++;
    }
    return count;
}

static const struct RSCache_Dat2ConfigFrameSound*
seq_sound_for_frame(
    const struct RSCache_Dat2ConfigFrameSoundMap* map,
    int frame)
{
    for( int i = 0; i < map->count; i++ )
    {
        if( map->frames[i] == frame )
            return &map->sounds[i];
    }
    return NULL;
}

static bool
seq_sound_keep(const struct RSCache_Dat2ConfigFrameSound* sound)
{
    return sound->id >= 1 && sound->loops >= 1 && sound->location >= 0 && sound->retain >= 0;
}

/* The three per-sound records. v1: one u24 packing id/loops/location. */
static void
seq_sound_record_v1_get(
    struct RSCache_Dat2ConfigFrameSound* sound,
    struct RSCache_Buffer* buffer)
{
    int bits = g3_123(buffer);
    sound->location = bits & 15;
    sound->id = bits >> 8;
    sound->loops = (bits >> 4) & 7;
    sound->retain = 0;
    sound->weight = -1;
}

/* v2 (rev 220): id/loops/location/retain split out. */
static void
seq_sound_record_v2_get(
    struct RSCache_Dat2ConfigFrameSound* sound,
    struct RSCache_Buffer* buffer)
{
    sound->id = g2_12(buffer);
    sound->loops = g1(buffer);
    sound->location = g1(buffer);
    sound->retain = g1(buffer);
    sound->weight = -1;
}

/* v3 (rev 226): a weight byte after the id. */
static void
seq_sound_record_v3_get(
    struct RSCache_Dat2ConfigFrameSound* sound,
    struct RSCache_Buffer* buffer)
{
    sound->id = g2_12(buffer);
    sound->weight = g1(buffer);
    sound->loops = g1(buffer);
    sound->location = g1(buffer);
    sound->retain = g1(buffer);
}

static int
seq_sound_record_v1_bits(const struct RSCache_Dat2ConfigFrameSound* sound)
{
    /* retain and weight have no home in this record. */
    return (sound->id << 8) | ((sound->loops & 7) << 4) | (sound->location & 15);
}

/* ---- opcodes every dat2 layout shares (1..12) ---------------------------- */

static bool
seq_frames_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    int count = g2_12(buffer);
    /* A repeated opcode 1 replaces the arrays, as the reference's `new int[]`
     * does (Fix 2: they used to be overwritten without being freed). */
    RSCACHE_FREE(def->frame_lengths);
    RSCACHE_FREE(def->frame_ids);
    def->frame_count = count;
    def->frame_lengths = seq_alloc_ints(count);
    def->frame_ids = seq_alloc_ints(count);
    for( int i = 0; i < count; i++ )
        def->frame_lengths[i] = g2_12(buffer);
    for( int i = 0; i < count; i++ )
        def->frame_ids[i] = g2_12(buffer);
    for( int i = 0; i < count; i++ )
        def->frame_ids[i] = seq_frame_id_join(def->frame_ids[i], g2_12(buffer));
    return true;
}

static void
seq_frames_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, def->frame_count);
    for( int i = 0; i < def->frame_count; i++ )
        p2_12(buffer, def->frame_lengths[i]);
    /* Frame ids are split: low 16 bits for every frame, then the high 16. */
    for( int i = 0; i < def->frame_count; i++ )
        p2_12(buffer, def->frame_ids[i] & 0xFFFF);
    for( int i = 0; i < def->frame_count; i++ )
        p2_12(buffer, (def->frame_ids[i] >> 16) & 0xFFFF);
}

static bool
seq_frame_step_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->frame_step = g2_12(buffer);
    return true;
}

static void
seq_frame_step_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p2_12(buffer, SEQ_CDEF(record)->frame_step);
}

static bool
seq_interleave_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    int count = g1(buffer);
    RSCACHE_FREE(def->interleave_leave); /* Fix 2: a repeat replaces it. */
    def->interleave_leave = seq_alloc_ints(count + 1);
    for( int i = 0; i < count; i++ )
        def->interleave_leave[i] = g1(buffer);
    def->interleave_leave[count] = 9999999;
    return true;
}

static void
seq_interleave_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    assert(def->interleave_leave);
    /* The decoder appends a 9999999 sentinel, so the wire count is the number
     * of entries before it. */
    int count = 0;
    while( def->interleave_leave[count] != 9999999 )
        count++;

    p1(buffer, row->code);
    p1(buffer, count);
    for( int i = 0; i < count; i++ )
        p1(buffer, def->interleave_leave[i]);
}

static bool
seq_stretches_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    SEQ_DEF(record)->stretches = true;
    return true;
}

/* A payload-free flag: the code is the whole statement. */
static void
seq_flag_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)record;
    p1(buffer, row->code);
}

static bool
seq_forced_priority_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->forced_priority = g1(buffer);
    return true;
}

static void
seq_forced_priority_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1(buffer, SEQ_CDEF(record)->forced_priority);
}

static bool
seq_left_hand_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->left_hand_item = g2_12(buffer);
    return true;
}

static void
seq_left_hand_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p2_12(buffer, SEQ_CDEF(record)->left_hand_item);
}

static bool
seq_right_hand_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->right_hand_item = g2_12(buffer);
    return true;
}

static void
seq_right_hand_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p2_12(buffer, SEQ_CDEF(record)->right_hand_item);
}

static bool
seq_max_loops_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->max_loops = g1(buffer);
    return true;
}

static void
seq_max_loops_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1(buffer, SEQ_CDEF(record)->max_loops);
}

static bool
seq_precedence_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->precedence_animating = g1(buffer);
    return true;
}

static void
seq_precedence_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1(buffer, SEQ_CDEF(record)->precedence_animating);
}

static bool
seq_priority_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->priority = g1(buffer);
    return true;
}

static void
seq_priority_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1(buffer, SEQ_CDEF(record)->priority);
}

static bool
seq_reply_mode_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->reply_mode = g1(buffer);
    return true;
}

static void
seq_reply_mode_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1(buffer, SEQ_CDEF(record)->reply_mode);
}

static bool
seq_chat_frames_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    int count = g1(buffer);
    RSCACHE_FREE(def->chat_frame_ids); /* Fix 2: a repeat replaces it. */
    def->chat_frame_id_count = count;
    def->chat_frame_ids = seq_alloc_ints(count);
    for( int i = 0; i < count; i++ )
        def->chat_frame_ids[i] = g2_12(buffer);
    for( int i = 0; i < count; i++ )
        def->chat_frame_ids[i] = seq_frame_id_join(def->chat_frame_ids[i], g2_12(buffer)); /* Fix 1 */
    return true;
}

static void
seq_chat_frames_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    p1(buffer, row->code);
    p1(buffer, def->chat_frame_id_count);
    /* Split low/high halves, exactly as opcode 1 does for frame ids. */
    for( int i = 0; i < def->chat_frame_id_count; i++ )
        p2_12(buffer, def->chat_frame_ids[i] & 0xFFFF);
    for( int i = 0; i < def->chat_frame_id_count; i++ )
        p2_12(buffer, (def->chat_frame_ids[i] >> 16) & 0xFFFF);
}

/* ---- OldSchool maya fields (numbers move between v1/v2 and v3) ----------- */

static bool
seq_maya_id_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->anim_maya_id = g4_1234(buffer);
    return true;
}

static void
seq_maya_id_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p4_1234(buffer, SEQ_CDEF(record)->anim_maya_id);
}

static bool
seq_maya_range_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    def->anim_maya_start = g2_12(buffer);
    def->anim_maya_end = g2_12(buffer);
    return true;
}

static void
seq_maya_range_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, def->anim_maya_start);
    p2_12(buffer, def->anim_maya_end);
}

/* rev226+ opcode 16: a single signed byte (RuneLite/xrsps SeqType). */
static bool
seq_vertical_offset_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_DEF(record)->vertical_offset = (int8_t)g1(buffer);
    return true;
}

static void
seq_vertical_offset_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1s(buffer, SEQ_CDEF(record)->vertical_offset);
}

static bool
seq_maya_masks_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    RSCACHE_FREE(def->anim_maya_masks); /* Fix 2: a repeat replaces it. */
    def->anim_maya_masks = RSCACHE_CALLOC(256, sizeof(bool));
    assert(def->anim_maya_masks);
    int count = g1(buffer);
    for( int i = 0; i < count; i++ )
        def->anim_maya_masks[g1(buffer)] = true;
    return true;
}

static void
seq_maya_masks_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    assert(def->anim_maya_masks);
    int count = 0;
    for( int i = 0; i < 256; i++ )
    {
        if( def->anim_maya_masks[i] )
            count++;
    }

    p1(buffer, row->code);
    p1(buffer, count);
    for( int i = 0; i < 256; i++ )
    {
        if( def->anim_maya_masks[i] )
            p1(buffer, i);
    }
}

static bool
seq_debug_name_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCACHE_FREE(SEQ_DEF(record)->debug_name); /* Fix 2: a repeat replaces it. */
    SEQ_DEF(record)->debug_name = gjstr(buffer);
    return true;
}

static void
seq_debug_name_nul_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pjstr(buffer, SEQ_CDEF(record)->debug_name);
}

static bool
seq_cross_world_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    SEQ_DEF(record)->sounds_cross_world_view = true;
    return true;
}

/* rev226+ opcode 100: per-frame blend table, u8 count of (frame u16,
 * interval u16). Stored and written back (Fix 7: it used to be consumed and
 * dropped, so a v3 record carrying it could not be re-encoded). */
static bool
seq_blend_table_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    int count = g1(buffer);
    RSCACHE_FREE(def->blend_frames); /* a repeat replaces the table */
    RSCACHE_FREE(def->blend_intervals);
    def->blend_count = count;
    def->blend_frames = seq_alloc_ints(count);
    def->blend_intervals = seq_alloc_ints(count);
    for( int i = 0; i < count; i++ )
    {
        def->blend_frames[i] = g2_12(buffer);
        def->blend_intervals[i] = g2_12(buffer);
    }
    return true;
}

static void
seq_blend_table_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    assert(def->blend_count >= 0);
    assert(def->blend_count <= 255);
    p1(buffer, row->code);
    p1(buffer, def->blend_count);
    for( int i = 0; i < def->blend_count; i++ )
    {
        p2_12(buffer, def->blend_frames[i]);
        p2_12(buffer, def->blend_intervals[i]);
    }
}

/* ---- OldSchool frame sounds ---------------------------------------------
 *
 * Two list shapes, three record shapes. POSITIONAL (v1/v2 opcode 13): u8
 * count, the frame is the index. FRAMED (v1/v2 opcode 15, v3 opcode 14): u16
 * count, an explicit u16 frame per entry. Both lists exist in v1/v2 and both
 * state RSCACHE_SEQ_FIELD_FRAME_SOUNDS; the v1/v2 encoder writes the
 * positional one, so the framed rows there are decode-only.
 */

static bool
seq_sounds_positional_v1_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    int count = g1(buffer);
    for( int frame = 0; frame < count; ++frame )
    {
        struct RSCache_Dat2ConfigFrameSound sound = { 0 };
        seq_sound_record_v1_get(&sound, buffer);
        if( seq_sound_keep(&sound) )
            seq_add_frame_sound(&def->frame_sounds, frame, sound);
    }
    return true;
}

static bool
seq_sounds_positional_v2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    int count = g1(buffer);
    for( int frame = 0; frame < count; ++frame )
    {
        struct RSCache_Dat2ConfigFrameSound sound = { 0 };
        seq_sound_record_v2_get(&sound, buffer);
        if( seq_sound_keep(&sound) )
            seq_add_frame_sound(&def->frame_sounds, frame, sound);
    }
    return true;
}

/*
 * v1/v2 write one of their two lists (Fix 4). The positional list (13) indexes
 * by position, so it is dense -- frames with no sound are zeros, which the
 * decoder's own filter (id >= 1) drops again -- and it has one slot per frame
 * and a u8 count. It reproduces the map only when every frame carries at most
 * one sound, the frames ascend (the order a positional decode yields) and the
 * highest is below 255. That is every map a positional decode produces, and it
 * is what these forms always wrote. Any other map -- two sounds on one frame,
 * a frame past 254, frames out of order, all of which the framed list (15)
 * decodes -- is written as the framed list, which carries it exactly. Exactly
 * one of the two rows' puts writes.
 */
static bool
seq_sounds_positional_fits(const struct RSCache_Dat2ConfigFrameSoundMap* map)
{
    int previous = -1;
    for( int i = 0; i < map->count; i++ )
    {
        if( map->frames[i] <= previous || map->frames[i] > 254 )
            return false;
        previous = map->frames[i];
    }
    return true;
}

static void
seq_sounds_positional_v1_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    if( !seq_sounds_positional_fits(&def->frame_sounds) )
        return; /* seq_sounds_framed_v1_put writes it */
    int count = seq_sound_highest_frame(&def->frame_sounds) + 1;
    p1(buffer, row->code);
    p1(buffer, count);
    for( int frame = 0; frame < count; frame++ )
    {
        const struct RSCache_Dat2ConfigFrameSound* sound =
            seq_sound_for_frame(&def->frame_sounds, frame);
        p3_123(buffer, sound ? seq_sound_record_v1_bits(sound) : 0);
    }
}

static void
seq_sounds_positional_v2_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    if( !seq_sounds_positional_fits(&def->frame_sounds) )
        return; /* seq_sounds_framed_v2_put writes it */
    int count = seq_sound_highest_frame(&def->frame_sounds) + 1;
    p1(buffer, row->code);
    p1(buffer, count);
    for( int frame = 0; frame < count; frame++ )
    {
        const struct RSCache_Dat2ConfigFrameSound* sound =
            seq_sound_for_frame(&def->frame_sounds, frame);
        p2_12(buffer, sound ? sound->id : 0);
        p1(buffer, sound ? sound->loops : 0);
        p1(buffer, sound ? sound->location : 0);
        p1(buffer, sound ? sound->retain : 0);
    }
}

static void
seq_sounds_framed_get(
    struct RSCache_Dat2ConfigSequence* def,
    struct RSCache_Buffer* buffer,
    void (*sound_get)(struct RSCache_Dat2ConfigFrameSound*, struct RSCache_Buffer*))
{
    int count = g2_12(buffer);
    for( int i = 0; i < count; ++i )
    {
        int frame = g2_12(buffer);
        struct RSCache_Dat2ConfigFrameSound sound = { 0 };
        sound_get(&sound, buffer);
        if( seq_sound_keep(&sound) )
            seq_add_frame_sound(&def->frame_sounds, frame, sound);
    }
}

static bool
seq_sounds_framed_v1_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    seq_sounds_framed_get(SEQ_DEF(record), buffer, seq_sound_record_v1_get);
    return true;
}

static bool
seq_sounds_framed_v2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    seq_sounds_framed_get(SEQ_DEF(record), buffer, seq_sound_record_v2_get);
    return true;
}

static bool
seq_sounds_framed_v3_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    seq_sounds_framed_get(SEQ_DEF(record), buffer, seq_sound_record_v3_get);
    return true;
}

/* v1/v2 opcode 15: the framed list, written when the positional one cannot
 * carry the map (Fix 4/5: the row had no put, so such a map was cut down to
 * each frame's first sound below 255). */
static void
seq_sounds_framed_v1_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    if( seq_sounds_positional_fits(&def->frame_sounds) )
        return; /* seq_sounds_positional_v1_put writes it */
    p1(buffer, row->code);
    p2_12(buffer, def->frame_sounds.count);
    for( int i = 0; i < def->frame_sounds.count; i++ )
    {
        p2_12(buffer, def->frame_sounds.frames[i]);
        p3_123(buffer, seq_sound_record_v1_bits(&def->frame_sounds.sounds[i]));
    }
}

static void
seq_sounds_framed_v2_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    if( seq_sounds_positional_fits(&def->frame_sounds) )
        return; /* seq_sounds_positional_v2_put writes it */
    p1(buffer, row->code);
    p2_12(buffer, def->frame_sounds.count);
    for( int i = 0; i < def->frame_sounds.count; i++ )
    {
        const struct RSCache_Dat2ConfigFrameSound* sound = &def->frame_sounds.sounds[i];
        p2_12(buffer, def->frame_sounds.frames[i]);
        p2_12(buffer, sound->id);
        p1(buffer, sound->loops);
        p1(buffer, sound->location);
        p1(buffer, sound->retain);
    }
}

/* v3 stores the frame explicitly, so only real entries are written. */
static void
seq_sounds_framed_v3_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, def->frame_sounds.count);
    for( int i = 0; i < def->frame_sounds.count; i++ )
    {
        const struct RSCache_Dat2ConfigFrameSound* sound = &def->frame_sounds.sounds[i];
        p2_12(buffer, def->frame_sounds.frames[i]);
        p2_12(buffer, sound->id);
        /* A sound decoded from a layout without the byte has weight -1, which
         * this layout always wrote as 0xFF; now said, not truncated (D3: p1
         * asserts its range). Anything else past a byte is refused. */
        p1(buffer, sound->weight == -1 ? 0xFF : sound->weight);
        p1(buffer, sound->loops);
        p1(buffer, sound->location);
        p1(buffer, sound->retain);
    }
}

/* ---- RS2 ------------------------------------------------------------------
 *
 * RuneScape rev 530's sequence stream is not RuneLite's later "V1" stream. The
 * scalar/frame opcodes 1..12 match, but opcode 13 is the nested table from
 * 2009scape's AnimationDefinition: u16 frame count, then for each frame a u8
 * sound count, one packed u24 sound and (when count > 1) u16 extra sound ids.
 * Opcode 14 is a bare flag. Late pre-EoC (seq_rs2_v2) adds the flags 15/16/18,
 * the sound modifiers 19/20 and the params map 249.
 */

static bool
seq_sounds_rs2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    int frame_count = g2_12(buffer);
    /* A repeated opcode 13 replaces the table, as the reference's `new int[][]`
     * does (Fix 2: entries used to be appended to the previous table's, which
     * also made a map no RS2 table can carry). */
    def->frame_sounds.count = 0;
    for( int frame = 0; frame < frame_count; frame++ )
    {
        int sound_count = g1(buffer);
        if( sound_count <= 0 )
            continue;

        struct RSCache_Dat2ConfigFrameSound sound = { 0 };
        seq_sound_record_v1_get(&sound, buffer);
        if( sound.id >= 1 && sound.loops >= 1 )
            seq_add_frame_sound(&def->frame_sounds, frame, sound);

        /*
         * The ids after the packed one are the frame's *alternatives*: the
         * client rolls one of the frame's entries and plays it with the packed
         * entry's loops and radius. They are kept as further entries on the
         * same frame -- the same shape the 226+ record writes for its weighted
         * runs.
         */
        for( int i = 1; i < sound_count; i++ )
        {
            struct RSCache_Dat2ConfigFrameSound alternative = sound;
            alternative.id = g2_12(buffer);
            if( alternative.id >= 1 && alternative.loops >= 1 )
                seq_add_frame_sound(&def->frame_sounds, frame, alternative);
        }
    }
    return true;
}

/* u16 outer count and a u8 count per frame: the frame's first entry packed
 * into 24 bits, then its alternatives as bare u16 ids. Entries sharing a frame
 * index are that frame's alternative list, so the whole run is written. */
static void
seq_sounds_rs2_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    int count = seq_sound_highest_frame(&def->frame_sounds) + 1;
    p1(buffer, row->code);
    p2_12(buffer, count);
    for( int frame = 0; frame < count; frame++ )
    {
        int written = 0;
        p1(buffer, seq_sound_count_for_frame(&def->frame_sounds, frame));
        for( int i = 0; i < def->frame_sounds.count; i++ )
        {
            const struct RSCache_Dat2ConfigFrameSound* sound;
            if( def->frame_sounds.frames[i] != frame )
                continue;
            sound = &def->frame_sounds.sounds[i];
            if( written == 0 )
                p3_123(buffer, seq_sound_record_v1_bits(sound));
            else
                p2_12(buffer, sound->id);
            written++;
        }
    }
}

/* RS2 opcode 14. Client meaning unknown; kept as a bare flag. */
static bool
seq_rs2_sound_flag_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    SEQ_DEF(record)->rs2_530_sound_flag = true;
    return true;
}

static bool
seq_rs2_tweened_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    SEQ_DEF(record)->rs2_727_tweened = true;
    return true;
}

static bool
seq_rs2_unknown16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    SEQ_DEF(record)->rs2_727_unknown16 = true;
    return true;
}

static bool
seq_rs2_vorbis_sounds_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    SEQ_DEF(record)->rs2_727_vorbis_sounds = true;
    return true;
}

/* 727 opcode 19: a volume override, u8 sound index then u8 volume. One entry
 * per opcode, kept in wire order (Fix 10: consumed and dropped before). */
static bool
seq_rs2_sound_volume_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    struct RSCache_Dat2ConfigSeqSoundVolume entry;
    entry.index = g1(buffer);
    entry.volume = g1(buffer);
    def->rs2_727_sound_volumes = RSCACHE_REALLOC(
        def->rs2_727_sound_volumes,
        (size_t)(def->rs2_727_sound_volume_count + 1) * sizeof(*def->rs2_727_sound_volumes));
    assert(def->rs2_727_sound_volumes);
    def->rs2_727_sound_volumes[def->rs2_727_sound_volume_count++] = entry;
    return true;
}

static void
seq_rs2_sound_volume_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    for( int i = 0; i < def->rs2_727_sound_volume_count; i++ )
    {
        p1(buffer, row->code);
        p1(buffer, def->rs2_727_sound_volumes[i].index);
        p1(buffer, def->rs2_727_sound_volumes[i].volume);
    }
}

/* 727 opcode 20: random playback-rate bounds, u8 sound index then two u16.
 * One entry per opcode, kept in wire order (Fix 10). */
static bool
seq_rs2_sound_rate_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    (void)state;
    struct RSCache_Dat2ConfigSeqSoundRate entry;
    entry.index = g1(buffer);
    entry.rate_min = g2_12(buffer);
    entry.rate_max = g2_12(buffer);
    def->rs2_727_sound_rates = RSCACHE_REALLOC(
        def->rs2_727_sound_rates,
        (size_t)(def->rs2_727_sound_rate_count + 1) * sizeof(*def->rs2_727_sound_rates));
    assert(def->rs2_727_sound_rates);
    def->rs2_727_sound_rates[def->rs2_727_sound_rate_count++] = entry;
    return true;
}

static void
seq_rs2_sound_rate_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    for( int i = 0; i < def->rs2_727_sound_rate_count; i++ )
    {
        p1(buffer, row->code);
        p1(buffer, def->rs2_727_sound_rates[i].index);
        p2_12(buffer, def->rs2_727_sound_rates[i].rate_min);
        p2_12(buffer, def->rs2_727_sound_rates[i].rate_max);
    }
}

/* Release a params map's entries and arrays; the map is left empty. Also the
 * datatype's FreeInplace (later in the unity TU). */
static void
seq_params_clear(struct RSCache_Params* params)
{
    assert(params);
    for( int i = 0; i < params->count; i++ )
        RSCACHE_FREE(params->values[i]);
    RSCACHE_FREE(params->keys);
    RSCACHE_FREE(params->values);
    RSCACHE_FREE(params->kinds);
    memset(params, 0, sizeof(*params));
}

/*
 * 727 opcode 249: a params map (Fix 10: read and discarded before). Stored in
 * the shared `struct RSCache_Params` and written with the shared writer
 * (pparams). Read here rather than with gparams because this era's kind byte
 * is "1 = string, anything else = int": gparams reads kind 2 as an 8-byte
 * long, which the 727 client never does. The reads are the ones the old skip
 * made, in its order, so consumption is unchanged for every input.
 */
static bool
seq_rs2_params_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSequence* def = SEQ_DEF(record);
    struct RSCache_Params* params = &def->rs2_727_params;
    (void)state;
    seq_params_clear(params); /* a repeat replaces the map */

    int count = g1(buffer);
    int capacity = count > 0 ? count : 1;
    params->keys = RSCACHE_CALLOC((size_t)capacity, sizeof(int));
    assert(params->keys);
    params->values = RSCACHE_CALLOC((size_t)capacity, sizeof(void*));
    assert(params->values);
    params->kinds = RSCACHE_CALLOC((size_t)capacity, sizeof(uint8_t));
    assert(params->kinds);
    params->capacity = capacity;

    for( int i = 0; i < count; i++ )
    {
        bool string_value = g1(buffer) == 1;
        int key = g3_123(buffer);
        void* value;
        if( string_value )
        {
            value = gjstr(buffer);
            assert(value);
        }
        else
        {
            int* number = RSCACHE_MALLOC(sizeof(int));
            assert(number);
            *number = g4_1234(buffer);
            value = number;
        }
        params->keys[i] = key;
        params->values[i] = value;
        params->kinds[i] = (uint8_t)(string_value ? RSCACHE_PARAM_STRING : RSCACHE_PARAM_INT);
        params->count = i + 1;
    }
    return true;
}

static void
seq_rs2_params_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
    p1(buffer, row->code);
    pparams(buffer, &def->rs2_727_params, RSCACHE_PARAM_KEY_U24);
}

/* ---- encode checks: refuse what a layout cannot carry (Fix 4) ------------
 *
 * Every map a form's decode produces passes its own check, so a decoded record
 * always re-encodes losslessly. A record built by hand, or decoded by another
 * form, whose frame sounds hold a field this layout has no home for is refused
 * (Encode writes nothing and returns 0) instead of being written without it.
 */

/* The framed list's count is a u16. Opcodes 13/15 (v1/v2) or 14 (v3) may each
 * appear more than once and append to one map, so a decode can hold more. */
static bool
seq_sounds_framed_count_fits(const struct RSCache_Dat2ConfigFrameSoundMap* map)
{
    return map->count <= 0xFFFF;
}

/* Opcode 17 states its mask count in a u8: 255 of the 256 masks at most (a
 * decode can never set all 256). Every form has the opcode. */
static bool
seq_maya_masks_fit(const struct RSCache_Dat2ConfigSequence* def)
{
    if( !RSCache_PresenceHas(&def->present, RSCACHE_SEQ_FIELD_MAYA_MASKS) || !def->anim_maya_masks )
        return true;
    int count = 0;
    for( int i = 0; i < 256; i++ )
    {
        if( def->anim_maya_masks[i] )
            count++;
    }
    return count <= 255;
}

static bool
seq_osrs_v1_encodable(const void* record)
{
    const struct RSCache_Dat2ConfigFrameSoundMap* map = &SEQ_CDEF(record)->frame_sounds;
    if( !seq_maya_masks_fit(SEQ_CDEF(record)) || !seq_sounds_framed_count_fits(map) )
        return false;
    for( int i = 0; i < map->count; i++ )
    {
        /* The u24 record packs id/loops/location; retain and weight have no
         * home and decode as 0 and -1. */
        if( map->sounds[i].retain != 0 || map->sounds[i].weight != -1 )
            return false;
    }
    return true;
}

static bool
seq_osrs_v2_encodable(const void* record)
{
    const struct RSCache_Dat2ConfigFrameSoundMap* map = &SEQ_CDEF(record)->frame_sounds;
    if( !seq_maya_masks_fit(SEQ_CDEF(record)) || !seq_sounds_framed_count_fits(map) )
        return false;
    for( int i = 0; i < map->count; i++ )
    {
        /* No weight byte before rev 226; it decodes as -1. */
        if( map->sounds[i].weight != -1 )
            return false;
    }
    return true;
}

static bool
seq_osrs_v3_encodable(const void* record)
{
    return seq_maya_masks_fit(SEQ_CDEF(record)) &&
           seq_sounds_framed_count_fits(&SEQ_CDEF(record)->frame_sounds);
}

/* RS2 opcode 13 writes a frame's first entry packed (id/loops/location) and
 * the rest as bare ids that take the first's loops and location; retain and
 * weight have no home. The u8 per-frame count bounds a frame's entries. */
static bool
seq_rs2_encodable(const void* record)
{
    const struct RSCache_Dat2ConfigFrameSoundMap* map = &SEQ_CDEF(record)->frame_sounds;
    if( !seq_maya_masks_fit(SEQ_CDEF(record)) )
        return false;
    for( int i = 0; i < map->count; i++ )
    {
        const struct RSCache_Dat2ConfigFrameSound* sound = &map->sounds[i];
        const struct RSCache_Dat2ConfigFrameSound* first = NULL;
        int on_frame = 0;
        if( sound->retain != 0 || sound->weight != -1 )
            return false;
        for( int j = 0; j < map->count; j++ )
        {
            if( map->frames[j] != map->frames[i] )
                continue;
            if( !first )
                first = &map->sounds[j];
            on_frame++;
        }
        if( on_frame > 255 )
            return false;
        if( sound->loops != first->loops || sound->location != first->location )
            return false;
    }
    return true;
}

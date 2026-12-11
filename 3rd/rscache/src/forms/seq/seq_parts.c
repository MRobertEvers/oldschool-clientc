/*
 * Parts of the dat2 sequence forms (seq_osrs_v1..v3, seq_rs2_v1..v2): one
 * `get`/`put` per opcode MEANING over `struct RSCache_Dat2ConfigSequence`,
 * listed by every form whose layout has that meaning, whatever number the
 * layout gives it (the maya id is 14 in v1/v2 and 13 in v3: one handler, and
 * the put writes `row->code`).
 *
 * Every body here is lifted from the pre-forms decoder/encoder
 * (dat2_config_sequence.c at d77a438d) unchanged in effect: byte-identical
 * output, identical records, including the quirks noted inline. test/
 * test_seq_forms.c holds them to that against a verbatim copy of the old code.
 */

#include "seq_forms.h"

#include "../../datatypes/dat2_config_sequence.h"
#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"

#include <assert.h>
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

/* OldSchool: log and carry on as if the code had no payload. That desyncs any
 * real payload -- the RS2 forms stop instead -- but it is what these eras
 * always did, and changing it is a behaviour change, not a migration. */
static bool
seq_unknown_skip_logged(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    printf("Unrecognized opcode %d\n", state->code);
    return true;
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
    /* A repeated opcode 1 replaces the arrays without freeing them: kept as the
     * old decoders had it (reported, not fixed, by the forms migration). */
    def->frame_count = count;
    def->frame_lengths = seq_alloc_ints(count);
    def->frame_ids = seq_alloc_ints(count);
    for( int i = 0; i < count; i++ )
        def->frame_lengths[i] = g2_12(buffer);
    for( int i = 0; i < count; i++ )
        def->frame_ids[i] = g2_12(buffer);
    for( int i = 0; i < count; i++ )
        def->frame_ids[i] += g2_12(buffer) << 16;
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
    def->chat_frame_id_count = count;
    def->chat_frame_ids = seq_alloc_ints(count);
    for( int i = 0; i < count; i++ )
        def->chat_frame_ids[i] = g2_12(buffer);
    for( int i = 0; i < count; i++ )
        def->chat_frame_ids[i] += g2_12(buffer) << 16;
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

/* rev226+ opcode 100: per-frame blend table (frame, interval pairs), consumed
 * to keep the stream aligned and not stored -- so it has no put. */
static bool
seq_blend_table_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int count = g1(buffer);
    for( int i = 0; i < count; i++ )
    {
        (void)g2_12(buffer); /* frame */
        (void)g2_12(buffer); /* interval */
    }
    return true;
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

/* v1/v2 index by position, so the list is dense: frames with no sound are
 * zeros, which the decoder's own filter (id >= 1) drops again. Only a frame's
 * first entry has a slot. */
static void
seq_sounds_positional_v1_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSequence* def = SEQ_CDEF(record);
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
        p1(buffer, sound->weight);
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
 * Opcode 14 is a bare flag. Late pre-EoC (seq_rs2_v2) adds the flags 15/16/18
 * and the decode-only 19/20/249.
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

/* 727 opcode 19: per-sound volume override. Not stored (the neutral record has
 * no 727 modifier arrays); consumed so the stream stays exact. */
static bool
seq_rs2_sound_volume_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    (void)g1(buffer);
    (void)g1(buffer);
    return true;
}

/* 727 opcode 20: per-sound random playback-rate bounds. Consumed, not stored. */
static bool
seq_rs2_sound_rate_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    (void)g1(buffer);
    (void)g2_12(buffer);
    (void)g2_12(buffer);
    return true;
}

/* 727 opcode 249: a params map, read and discarded. */
static bool
seq_rs2_params_skip_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int count = g1(buffer);
    for( int i = 0; i < count; i++ )
    {
        bool string_value = g1(buffer) == 1;
        (void)g3_123(buffer);
        if( string_value )
        {
            char* value = gjstr(buffer);
            RSCACHE_FREE(value);
        }
        else
            (void)g4_1234(buffer);
    }
    return true;
}

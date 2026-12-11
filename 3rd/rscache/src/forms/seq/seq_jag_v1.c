/*
 * seq_jag_v1: a dat1 (jagfile) "seq.dat" entry, `struct RSCache_Dat1ConfigSeq`.
 * SeqType.unpack in the LostCity JavaClient; every dat1 revision (lc225 ..
 * lc289) uses it.
 *
 *   1  frame count u8, then per frame: frame u16, iframe u16 (65535 -> -1),
 *      delay u16
 *   2  loops    3  walkmerge list (u8 count, u8 each; 9999999 appended)
 *   4  stretches    5  priority    6/7 replaceheld left/right (u16)
 *   8  maxloops    9/10 preanim/postanim move    11 duplicatebehavior
 *
 * The record has no presence bits: every row is NO_FIELD and each `put`
 * writes its opcode when the value differs from the type's default, which is
 * what the encoder always did. An unknown code is logged and stops the entry
 * (entries are only sequentially addressable, so it desynchronises the rest of
 * the table either way).
 */

#include "seq_forms.h"

#include "../../datatypes/dat1_config_seq.h"
#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define SEQ_JAG(record) ((struct RSCache_Dat1ConfigSeq*)(record))
#define SEQ_CJAG(record) ((const struct RSCache_Dat1ConfigSeq*)(record))

/* Zero, then the seven non-zero defaults (dat1_config_seq.h,
 * RSCache_Dat1ConfigSeqInit, which calls this). */
static void
seq_jag_init(void* record)
{
    struct RSCache_Dat1ConfigSeq* seq = SEQ_JAG(record);
    memset(seq, 0, sizeof(*seq));
    seq->loops = -1;
    seq->priority = 5;
    seq->replaceheldleft = -1;
    seq->replaceheldright = -1;
    seq->maxloops = 99;
    seq->preanim_move = -1;
    seq->postanim_move = -1;
    seq->duplicate_behavior = -1;
}

static bool
seq_jag_unknown_stop_logged(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    printf("Unrecognized dat1 seq opcode %d\n", state->code);
    return false;
}

static int*
seq_jag_alloc_ints(int count)
{
    /* At least one element: a zero count must not read as a failed allocation. */
    int* values = RSCACHE_CALLOC((size_t)(count > 0 ? count : 1), sizeof(int));
    assert(values);
    return values;
}

static bool
seq_jag_frames_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigSeq* seq = SEQ_JAG(record);
    (void)state;
    seq->frame_count = g1(buffer);
    /* A repeated opcode 1 replaces the arrays (last wins); they used to be
     * overwritten without being freed. record_init zeroes the record, so these
     * are NULL or this record's own. */
    RSCACHE_FREE(seq->frames);
    RSCACHE_FREE(seq->iframes);
    RSCACHE_FREE(seq->delay);
    seq->frames = seq_jag_alloc_ints(seq->frame_count);
    seq->iframes = seq_jag_alloc_ints(seq->frame_count);
    seq->delay = seq_jag_alloc_ints(seq->frame_count);
    for( int i = 0; i < seq->frame_count; i++ )
    {
        int iframe;
        seq->frames[i] = g2_12(buffer);
        iframe = g2_12(buffer);
        seq->iframes[i] = iframe == 65535 ? -1 : iframe;
        seq->delay[i] = g2_12(buffer);
    }
    return true;
}

static void
seq_jag_frames_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat1ConfigSeq* seq = SEQ_CJAG(record);
    if( seq->frame_count <= 0 )
        return;
    assert(seq->frames);
    assert(seq->iframes);
    assert(seq->delay);
    p1(buffer, row->code);
    p1(buffer, seq->frame_count);
    for( int i = 0; i < seq->frame_count; i++ )
    {
        p2_12(buffer, seq->frames[i]);
        p2_12(buffer, seq->iframes[i] == -1 ? 65535 : seq->iframes[i]);
        p2_12(buffer, seq->delay[i]);
    }
}

static bool
seq_jag_loops_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SEQ_JAG(record)->loops = g2_12(buffer);
    return true;
}

static void
seq_jag_loops_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat1ConfigSeq* seq = SEQ_CJAG(record);
    if( seq->loops == -1 )
        return;
    p1(buffer, row->code);
    p2_12(buffer, seq->loops);
}

static bool
seq_jag_walkmerge_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat1ConfigSeq* seq = SEQ_JAG(record);
    (void)state;
    int count = g1(buffer);
    RSCACHE_FREE(seq->walkmerge); /* a repeat replaces it (it used to leak) */
    seq->walkmerge = seq_jag_alloc_ints(count + 1);
    for( int i = 0; i < count; i++ )
        seq->walkmerge[i] = g1(buffer);
    seq->walkmerge[count] = 9999999;
    return true;
}

/* Entries before the 9999999 sentinel the decoder appends. Also the
 * datatype's encode bound (later in the unity TU). */
static int
seq_jag_walkmerge_count(const struct RSCache_Dat1ConfigSeq* seq)
{
    assert(seq);
    if( !seq->walkmerge )
        return 0;
    int count = 0;
    while( seq->walkmerge[count] != 9999999 )
        count++;
    return count;
}

static void
seq_jag_walkmerge_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat1ConfigSeq* seq = SEQ_CJAG(record);
    int count = seq_jag_walkmerge_count(seq);
    if( count <= 0 )
        return;
    p1(buffer, row->code);
    p1(buffer, count);
    for( int i = 0; i < count; i++ )
        p1(buffer, seq->walkmerge[i]);
    /* The 9999999 sentinel is the decoder's, not the wire's. */
}

static bool
seq_jag_stretches_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    SEQ_JAG(record)->stretches = true;
    return true;
}

static void
seq_jag_stretches_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( SEQ_CJAG(record)->stretches )
        p1(buffer, row->code);
}

/* The scalar opcodes 5..11 differ only in field, width and default, so each is
 * a get/put pair over one field. */
#define SEQ_JAG_SCALAR(NAME, FIELD, GET, PUT, DEFAULT)                                             \
    static bool seq_jag_##NAME##_get(                                                              \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        SEQ_JAG(record)->FIELD = GET(buffer);                                                      \
        return true;                                                                               \
    }                                                                                              \
    static void seq_jag_##NAME##_put(                                                              \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        if( SEQ_CJAG(record)->FIELD == (DEFAULT) )                                                 \
            return;                                                                                \
        p1(buffer, row->code);                                                                     \
        PUT(buffer, SEQ_CJAG(record)->FIELD);                                                      \
    }

SEQ_JAG_SCALAR(priority, priority, g1, p1, 5)
SEQ_JAG_SCALAR(replaceheldleft, replaceheldleft, g2_12, p2_12, -1)
SEQ_JAG_SCALAR(replaceheldright, replaceheldright, g2_12, p2_12, -1)
SEQ_JAG_SCALAR(maxloops, maxloops, g1, p1, 99)
SEQ_JAG_SCALAR(preanim_move, preanim_move, g1, p1, -1)
SEQ_JAG_SCALAR(postanim_move, postanim_move, g1, p1, -1)
SEQ_JAG_SCALAR(duplicate_behavior, duplicate_behavior, g1, p1, -1)

#undef SEQ_JAG_SCALAR

// clang-format off
#define SEQ_JAG_V1_ROWS(F, ROW, PUT)                                                                      \
    ROW(F, 1,  RSCACHE_OP_NO_FIELD, seq_jag_frames_get,             seq_jag_frames_put)                     \
    ROW(F, 2,  RSCACHE_OP_NO_FIELD, seq_jag_loops_get,              seq_jag_loops_put)                      \
    ROW(F, 3,  RSCACHE_OP_NO_FIELD, seq_jag_walkmerge_get,          seq_jag_walkmerge_put)                  \
    ROW(F, 4,  RSCACHE_OP_NO_FIELD, seq_jag_stretches_get,          seq_jag_stretches_put)                  \
    ROW(F, 5,  RSCACHE_OP_NO_FIELD, seq_jag_priority_get,           seq_jag_priority_put)                   \
    ROW(F, 6,  RSCACHE_OP_NO_FIELD, seq_jag_replaceheldleft_get,    seq_jag_replaceheldleft_put)            \
    ROW(F, 7,  RSCACHE_OP_NO_FIELD, seq_jag_replaceheldright_get,   seq_jag_replaceheldright_put)           \
    ROW(F, 8,  RSCACHE_OP_NO_FIELD, seq_jag_maxloops_get,           seq_jag_maxloops_put)                   \
    ROW(F, 9,  RSCACHE_OP_NO_FIELD, seq_jag_preanim_move_get,       seq_jag_preanim_move_put)               \
    ROW(F, 10, RSCACHE_OP_NO_FIELD, seq_jag_postanim_move_get,      seq_jag_postanim_move_put)              \
    ROW(F, 11, RSCACHE_OP_NO_FIELD, seq_jag_duplicate_behavior_get, seq_jag_duplicate_behavior_put)
// clang-format on

RSCACHE_OP_FORM_TABLES(seq_jag_v1, SEQ_JAG_V1_ROWS)

const struct RSCache_OpForm seq_jag_v1 = {
    .name = "seq_jag_v1",
    RSCACHE_OP_FORM_ROWS(seq_jag_v1),
    .record_size = sizeof(struct RSCache_Dat1ConfigSeq),
    .presence_offset = RSCACHE_OP_NO_PRESENCE,
    .record_init = seq_jag_init,
    .unknown = seq_jag_unknown_stop_logged,
    .finish = NULL,
    .encode_check = NULL,
};

/*
 * The opcode-stream driver (src/forms/parts/opstream.h), on a toy form.
 *
 * Each group pins one promise the forms built on the driver rely on: rows are
 * written in TABLE order (not numeric), decoded by code; a code the form does
 * not list stops the record (or is skipped when the form's `unknown` hook says
 * so); a short read ends the stream with the latch set; decode-only and
 * encode-only rows; state (prev_code, scratch) reaches the handlers; `finish`
 * runs whatever ended the loop and sees why; `encode_check` refuses.
 */
#include "rscache_test.h"

#include "forms/parts/opstream.h"
#include "rscache_presence.h"

#include <stdint.h>
#include <string.h>

enum
{
    TOY_FIELD_A = 0,
    TOY_FIELD_B,
    TOY_FIELD_C,
    TOY_FIELD_LIST,
};

struct ToyRecord
{
    struct RSCache_Presence present;
    int init_calls;
    int a;
    int b;
    int c;
    int list[8];
    int list_count;
    int prev_seen_by_b;
    int skipped_unknowns;
    int finish_end;
    int finish_calls;
    int finish_position;
    int scratch_sum;
    int reject_on;
    bool refuse_encode;
};

#define TOY(r) ((struct ToyRecord*)(r))
#define CTOY(r) ((const struct ToyRecord*)(r))

static void
toy_init(void* record)
{
    struct ToyRecord* t = TOY(record);
    int reject_on = t->reject_on;
    bool refuse = t->refuse_encode;
    int init_calls = t->init_calls;
    memset(t, 0, sizeof(*t));
    t->a = -1;
    t->b = -1;
    t->c = -1;
    t->reject_on = reject_on;
    t->refuse_encode = refuse;
    t->init_calls = init_calls + 1;
}

static bool
toy_a_get(void* r, struct RSCache_Buffer* b, struct RSCache_OpState* s)
{
    TOY(r)->a = g1(b);
    s->scratch[0] += TOY(r)->a;
    return TOY(r)->reject_on != 1;
}

static void
toy_a_put(const void* r, struct RSCache_Buffer* b, const struct RSCache_OpRow* row)
{
    p1(b, row->code);
    p1(b, CTOY(r)->a);
}

static bool
toy_b_get(void* r, struct RSCache_Buffer* b, struct RSCache_OpState* s)
{
    TOY(r)->b = g2_12(b);
    TOY(r)->prev_seen_by_b = s->prev_code;
    return true;
}

static void
toy_b_put(const void* r, struct RSCache_Buffer* b, const struct RSCache_OpRow* row)
{
    p1(b, row->code);
    p2_12(b, CTOY(r)->b);
}

/* No presence field: the put decides from the value (dat1 style). */
static bool
toy_c_get(void* r, struct RSCache_Buffer* b, struct RSCache_OpState* s)
{
    (void)s;
    TOY(r)->c = g1(b);
    return true;
}

static void
toy_c_put(const void* r, struct RSCache_Buffer* b, const struct RSCache_OpRow* row)
{
    if( CTOY(r)->c == -1 )
        return;
    p1(b, row->code);
    p1(b, CTOY(r)->c);
}

/* One entry per opcode: the put writes its code once per entry. */
static bool
toy_list_get(void* r, struct RSCache_Buffer* b, struct RSCache_OpState* s)
{
    (void)s;
    struct ToyRecord* t = TOY(r);
    int v = g1(b);
    if( t->list_count < 8 )
        t->list[t->list_count++] = v;
    return true;
}

static void
toy_list_put(const void* r, struct RSCache_Buffer* b, const struct RSCache_OpRow* row)
{
    for( int i = 0; i < CTOY(r)->list_count; i++ )
    {
        p1(b, row->code);
        p1(b, CTOY(r)->list[i]);
    }
}

/* Decode-only: a payload consumed and not kept. */
static bool
toy_skip_get(void* r, struct RSCache_Buffer* b, struct RSCache_OpState* s)
{
    (void)r;
    (void)s;
    (void)g2_12(b);
    return true;
}

/* Encode-only: written as code 40 at the FRONT when b > 1000, sharing code 40
 * with the decode row further down. */
static void
toy_b_wide_put(const void* r, struct RSCache_Buffer* b, const struct RSCache_OpRow* row)
{
    if( CTOY(r)->b <= 1000 )
        return;
    p1(b, row->code);
    p2_12(b, CTOY(r)->b);
}

static bool
toy_wide_get(void* r, struct RSCache_Buffer* b, struct RSCache_OpState* s)
{
    (void)s;
    TOY(r)->b = g2_12(b);
    return true;
}

static void
toy_finish(void* r, struct RSCache_Buffer* b, const struct RSCache_OpState* s)
{
    TOY(r)->finish_end = (int)s->end;
    TOY(r)->finish_calls++;
    TOY(r)->finish_position = (int)b->position;
    TOY(r)->scratch_sum = (int)s->scratch[0];
}

static bool
toy_unknown_skip(void* r, struct RSCache_Buffer* b, struct RSCache_OpState* s)
{
    (void)b;
    (void)s;
    TOY(r)->skipped_unknowns++;
    return true;
}

static bool
toy_encode_check(const void* r)
{
    return !CTOY(r)->refuse_encode;
}

/* Encode order deliberately NOT numeric: 9, then 2, then 5, 7, 30, 40. */
// clang-format off
#define TOY_ROWS(F, ROW, PUT)                                             \
    PUT(F, 40, TOY_FIELD_B,          toy_b_wide_put)                      \
    ROW(F, 9,  TOY_FIELD_B,          toy_b_get,    toy_b_put)             \
    ROW(F, 2,  TOY_FIELD_A,          toy_a_get,    toy_a_put)             \
    ROW(F, 5,  RSCACHE_OP_NO_FIELD,  toy_c_get,    toy_c_put)             \
    ROW(F, 7,  TOY_FIELD_LIST,       toy_list_get, toy_list_put)          \
    ROW(F, 30, RSCACHE_OP_NO_FIELD,  toy_skip_get, NULL)                  \
    ROW(F, 40, TOY_FIELD_B,          toy_wide_get, NULL)
// clang-format on

RSCACHE_OP_FORM_TABLES(toy_stop, TOY_ROWS)
RSCACHE_OP_FORM_TABLES(toy_skip, TOY_ROWS)

static const struct RSCache_OpForm toy_stop = {
    .name = "toy_stop",
    RSCACHE_OP_FORM_ROWS(toy_stop),
    .record_size = sizeof(struct ToyRecord),
    .presence_offset = (int)offsetof(struct ToyRecord, present),
    .record_init = toy_init,
    .unknown = NULL,
    .finish = toy_finish,
    .encode_check = toy_encode_check,
};

static const struct RSCache_OpForm toy_skip = {
    .name = "toy_skip",
    RSCACHE_OP_FORM_ROWS(toy_skip),
    .record_size = sizeof(struct ToyRecord),
    .presence_offset = (int)offsetof(struct ToyRecord, present),
    .record_init = toy_init,
    .unknown = toy_unknown_skip,
    .finish = toy_finish,
    .encode_check = NULL,
};

static enum RSCache_OpEnd
decode(const struct RSCache_OpForm* form, struct ToyRecord* t, const uint8_t* bytes, int size, struct RSCache_Buffer* out_buffer)
{
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)bytes, (uint32_t)size);
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(form, t, &buffer);
    if( out_buffer )
        *out_buffer = buffer;
    return end;
}

static void
test_tables(void)
{
    RSCACHE_TEST_GROUP("tables: generated index agrees with rows");
    RSCACHE_CHECK(RSCache_OpFormVerify(&toy_stop));
    RSCACHE_CHECK(RSCache_OpFormVerify(&toy_skip));
    RSCACHE_CHECK_EQ(toy_stop.row_count, 7);
    /* The decode row for 40 is the ROW, not the encode-only PUT before it. */
    RSCACHE_CHECK(RSCache_OpFormRow(&toy_stop, 40) == &toy_stop.rows[6]);
    RSCACHE_CHECK(RSCache_OpFormRow(&toy_stop, 9) == &toy_stop.rows[1]);
    RSCACHE_CHECK(RSCache_OpFormRow(&toy_stop, 3) == NULL);
    RSCACHE_CHECK(RSCache_OpFormRow(&toy_stop, 0) == NULL);
}

static void
test_decode_and_presence(void)
{
    RSCACHE_TEST_GROUP("decode: by code, presence set per row, init and finish");
    const uint8_t bytes[] = { 2, 11, 9, 0x01, 0x02, 5, 0, 7, 4, 7, 5, 30, 0xAA, 0xBB, 0 };
    struct ToyRecord t = { 0 };
    struct RSCache_Buffer buffer;
    enum RSCache_OpEnd end = decode(&toy_stop, &t, bytes, (int)sizeof(bytes), &buffer);

    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_TERMINATOR);
    RSCACHE_CHECK_EQ(buffer.position, sizeof(bytes));
    RSCACHE_CHECK_EQ(t.init_calls, 1);
    RSCACHE_CHECK_EQ(t.a, 11);
    RSCACHE_CHECK_EQ(t.b, 0x0102);
    RSCACHE_CHECK_EQ(t.c, 0);
    RSCACHE_CHECK_EQ(t.list_count, 2);
    RSCACHE_CHECK_EQ(t.list[0], 4);
    RSCACHE_CHECK_EQ(t.list[1], 5);
    RSCACHE_CHECK(RSCache_PresenceHas(&t.present, TOY_FIELD_A));
    RSCACHE_CHECK(RSCache_PresenceHas(&t.present, TOY_FIELD_B));
    RSCACHE_CHECK(RSCache_PresenceHas(&t.present, TOY_FIELD_LIST));
    RSCACHE_CHECK(!RSCache_PresenceHas(&t.present, TOY_FIELD_C));
    RSCACHE_CHECK_EQ(t.finish_calls, 1);
    RSCACHE_CHECK_EQ(t.finish_end, RSCACHE_OP_END_TERMINATOR);
    RSCACHE_CHECK_EQ(t.finish_position, sizeof(bytes));
}

static void
test_state(void)
{
    RSCACHE_TEST_GROUP("state: prev_code and scratch reach the handlers and finish");
    const uint8_t bytes[] = { 2, 3, 7, 1, 9, 0, 1, 2, 4, 0 };
    struct ToyRecord t = { 0 };
    decode(&toy_stop, &t, bytes, (int)sizeof(bytes), NULL);
    RSCACHE_CHECK_EQ(t.prev_seen_by_b, 7);
    /* scratch[0] summed both a's; finish saw it. */
    RSCACHE_CHECK_EQ(t.scratch_sum, 7);

    const uint8_t first[] = { 9, 0, 1, 0 };
    struct ToyRecord u = { 0 };
    decode(&toy_stop, &u, first, (int)sizeof(first), NULL);
    RSCACHE_CHECK_EQ(u.prev_seen_by_b, -1);
}

static void
test_unknown(void)
{
    RSCACHE_TEST_GROUP("unknown: stops after the code byte, or is skipped by the hook");
    const uint8_t bytes[] = { 2, 1, 3, 2, 9, 0, 5, 0 };
    struct ToyRecord t = { 0 };
    struct RSCache_Buffer buffer;
    enum RSCache_OpEnd end = decode(&toy_stop, &t, bytes, (int)sizeof(bytes), &buffer);
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_UNKNOWN);
    RSCACHE_CHECK_EQ(buffer.position, 3);
    RSCACHE_CHECK_EQ(t.a, 1);
    RSCACHE_CHECK_EQ(t.b, -1);
    RSCACHE_CHECK_EQ(t.finish_calls, 1);
    RSCACHE_CHECK_EQ(t.finish_end, RSCACHE_OP_END_UNKNOWN);
    RSCACHE_CHECK_EQ(t.finish_position, 3);

    struct ToyRecord u = { 0 };
    end = decode(&toy_skip, &u, bytes, (int)sizeof(bytes), &buffer);
    /* Skipped as payload-free: 3, then "2" reads as opcode 2 with payload 9. */
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_TERMINATOR);
    RSCACHE_CHECK_EQ(u.skipped_unknowns, 1);
    RSCACHE_CHECK_EQ(u.a, 9);
}

static void
test_short_read(void)
{
    RSCACHE_TEST_GROUP("short read: the stream ends, the latch is set, finish runs");
    const uint8_t bytes[] = { 2, 4, 9, 1 };
    struct ToyRecord t = { 0 };
    struct RSCache_Buffer buffer;
    enum RSCache_OpEnd end = decode(&toy_stop, &t, bytes, (int)sizeof(bytes), &buffer);
    /* 9's g2 is short: it returns 0 without advancing and latches, and the
     * driver ends the record there (D1) instead of reading the lone byte as
     * the next code. A truncated record consumes nothing. */
    RSCACHE_CHECK(RSCache_BufferShortRead(&buffer));
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_SHORT_READ);
    RSCACHE_CHECK_EQ(t.a, 4);
    RSCACHE_CHECK_EQ(t.b, 0);
    RSCACHE_CHECK_EQ(t.finish_calls, 1);
    RSCACHE_CHECK_EQ(t.finish_end, RSCACHE_OP_END_SHORT_READ);
    RSCACHE_CHECK_EQ(t.finish_position, 0);

    /* No zero code before the end: truncated too (every record ends in one). */
    const uint8_t none[] = { 2, 4 };
    struct ToyRecord u = { 0 };
    end = decode(&toy_stop, &u, none, (int)sizeof(none), &buffer);
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_EXHAUSTED);
    RSCACHE_CHECK_EQ(u.finish_end, RSCACHE_OP_END_EXHAUSTED);
    RSCACHE_CHECK_EQ(u.finish_position, 0);
    RSCACHE_CHECK(!RSCache_BufferShortRead(&buffer));

    struct ToyRecord v = { 0 };
    end = decode(&toy_stop, &v, none, 0, &buffer);
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_EXHAUSTED);
    RSCACHE_CHECK_EQ(v.init_calls, 1);
    RSCACHE_CHECK_EQ(v.finish_calls, 1);
}

static void
test_reject(void)
{
    RSCACHE_TEST_GROUP("reject: a get returning false ends the record without its bit");
    const uint8_t bytes[] = { 9, 0, 2, 2, 7, 5, 0 };
    struct ToyRecord t = { 0 };
    t.reject_on = 1;
    enum RSCache_OpEnd end = decode(&toy_stop, &t, bytes, (int)sizeof(bytes), NULL);
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_REJECTED);
    RSCACHE_CHECK_EQ(t.a, 7);
    RSCACHE_CHECK(!RSCache_PresenceHas(&t.present, TOY_FIELD_A));
    RSCACHE_CHECK(RSCache_PresenceHas(&t.present, TOY_FIELD_B));
    RSCACHE_CHECK_EQ(t.finish_end, RSCACHE_OP_END_REJECTED);
    RSCACHE_CHECK_EQ(t.list_count, 0);
}

static void
test_encode_order(void)
{
    RSCACHE_TEST_GROUP("encode: table order, presence gates, value-decided rows, repeats");
    struct ToyRecord t = { 0 };
    toy_init(&t);
    t.a = 3;
    t.b = 0x0203;
    t.c = 6;
    t.list[0] = 8;
    t.list[1] = 9;
    t.list_count = 2;
    RSCache_PresenceSet(&t.present, TOY_FIELD_A);
    RSCache_PresenceSet(&t.present, TOY_FIELD_B);
    RSCache_PresenceSet(&t.present, TOY_FIELD_LIST);

    uint8_t out[64];
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, sizeof(out));
    uint32_t n = RSCache_OpStreamEncode(&toy_stop, &t, &buffer);
    const uint8_t want[] = { 9, 2, 3, 2, 3, 5, 6, 7, 8, 7, 9, 0 };
    RSCACHE_CHECK_EQ(n, sizeof(want));
    RSCACHE_CHECK(n == sizeof(want) && memcmp(out, want, sizeof(want)) == 0);

    /* Absent bit: not written even with a value. c at its default: not written. */
    RSCache_PresenceClear(&t.present, TOY_FIELD_A);
    t.c = -1;
    RSCache_BufferInit(&buffer, out, sizeof(out));
    n = RSCache_OpStreamEncode(&toy_stop, &t, &buffer);
    const uint8_t want2[] = { 9, 2, 3, 7, 8, 7, 9, 0 };
    RSCACHE_CHECK(n == sizeof(want2) && memcmp(out, want2, sizeof(want2)) == 0);

    /* Wide b: the encode-only row at the front writes 40, and the 9 row too
     * (each row decides for itself -- the toy's 9 does not defer). */
    t.b = 5000;
    RSCache_PresenceClear(&t.present, TOY_FIELD_LIST);
    RSCache_BufferInit(&buffer, out, sizeof(out));
    n = RSCache_OpStreamEncode(&toy_stop, &t, &buffer);
    const uint8_t want3[] = { 40, 0x13, 0x88, 9, 0x13, 0x88, 0 };
    RSCACHE_CHECK(n == sizeof(want3) && memcmp(out, want3, sizeof(want3)) == 0);

    /* Round trip of the first record through decode. */
    struct ToyRecord back = { 0 };
    decode(&toy_stop, &back, want, (int)sizeof(want), NULL);
    RSCACHE_CHECK_EQ(back.a, 3);
    RSCACHE_CHECK_EQ(back.b, 0x0203);
    RSCACHE_CHECK_EQ(back.c, 6);
    RSCACHE_CHECK_EQ(back.list_count, 2);

    /* Encoding from a non-zero position returns only what this call wrote. */
    RSCache_BufferInit(&buffer, out, sizeof(out));
    p1(&buffer, 0xEE);
    toy_init(&t);
    n = RSCache_OpStreamEncode(&toy_stop, &t, &buffer);
    RSCACHE_CHECK_EQ(n, 1);
    RSCACHE_CHECK_EQ(buffer.position, 2);
}

static void
test_encode_check(void)
{
    RSCACHE_TEST_GROUP("encode_check: a refused record writes nothing and returns 0");
    struct ToyRecord t = { 0 };
    toy_init(&t);
    t.refuse_encode = true;
    uint8_t out[8] = { 0 };
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, sizeof(out));
    RSCACHE_CHECK_EQ(RSCache_OpStreamEncode(&toy_stop, &t, &buffer), 0);
    RSCACHE_CHECK_EQ(buffer.position, 0);
}

static void
test_decode_op(void)
{
    RSCACHE_TEST_GROUP("decode_op: one opcode, presence set, unknown is false, no hooks");
    const uint8_t payload[] = { 0x01, 0x02 };
    struct ToyRecord t = { 0 };
    struct RSCache_OpState state;
    struct RSCache_Buffer buffer;
    RSCache_OpStateInit(&state, &toy_skip);
    RSCache_BufferInit(&buffer, (uint8_t*)payload, sizeof(payload));
    RSCACHE_CHECK(RSCache_OpStreamDecodeOp(&toy_skip, &t, 9, &buffer, &state));
    RSCACHE_CHECK_EQ(t.b, 0x0102);
    RSCACHE_CHECK(RSCache_PresenceHas(&t.present, TOY_FIELD_B));
    RSCACHE_CHECK_EQ(state.prev_code, 9);
    RSCACHE_CHECK(!RSCache_OpStreamDecodeOp(&toy_skip, &t, 3, &buffer, &state));
    RSCACHE_CHECK_EQ(t.skipped_unknowns, 0);
    RSCACHE_CHECK_EQ(t.init_calls, 0);
    RSCACHE_CHECK_EQ(t.finish_calls, 0);
}

int
main(void)
{
    test_tables();
    test_decode_and_presence();
    test_state();
    test_unknown();
    test_short_read();
    test_reject();
    test_encode_order();
    test_encode_check();
    test_decode_op();

    if( rscache_test_failures )
    {
        printf("opstream: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("opstream: %d checks passed\n", rscache_test_checks);
    return 0;
}

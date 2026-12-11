/*
 * Parts of the bas forms (bas_rs2_v1, bas_rs2_v2) over `struct
 * RSCache_Dat2ConfigBas`: BasType / render-animation config, RS2 config group
 * 32. Opcode widths per rs-map-viewer's BasType.ts; only the motion fields are
 * stored, every other opcode is consumed so the stream stays aligned.
 *
 * The two layouts differ only in how a sequence reference is written: u16 with
 * 65535 as -1 (v1), or BigSmart (v2, rev 727). Each such opcode therefore has a
 * `_u16_` and a `_bs_` get. There is ONE set of puts, shared, and it writes u16
 * whatever the form -- the pre-forms encoder had no codec parameter. That is a
 * known gap of the encoder (a v2 record re-encodes in v1's width), reproduced
 * here, not introduced.
 *
 * The record has no presence bits: rows are NO_FIELD and each put writes when
 * the value is set (>= 0).
 */

#include "seq_forms.h"

#include "../../datatypes/dat2_config_bas.h"
#include "../../rsbuffer.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define BAS_DEF(record) ((struct RSCache_Dat2ConfigBas*)(record))
#define BAS_CDEF(record) ((const struct RSCache_Dat2ConfigBas*)(record))

static void
bas_init(void* record)
{
    struct RSCache_Dat2ConfigBas* bas = BAS_DEF(record);
    memset(bas, 0, sizeof(*bas));
    bas->idle_seq_id = -1;
    bas->walk_seq_id = -1;
    bas->walk_back_seq_id = -1;
    bas->walk_left_seq_id = -1;
    bas->walk_right_seq_id = -1;
}

/* Logged and stopped; `_consumed` is then left as it was (0). */
static bool
bas_unknown_stop_logged(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    printf("BasType: Unknown opcode: %d\n", state->code);
    return false;
}

/* `_consumed` on the zero code or at the end of the bytes; an unknown code
 * leaves it unset, which is how a caller tells the two apart. */
static void
bas_finish(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    if( state->end != RSCACHE_OP_END_UNKNOWN )
        BAS_DEF(record)->_consumed = (int)buffer->position;
}

/* ---- sequence references, per width -------------------------------------- */

static int
bas_seq_u16(struct RSCache_Buffer* buffer)
{
    int value = g2_12(buffer);
    return value == 0xFFFF ? -1 : value;
}

static int
bas_seq_bs(struct RSCache_Buffer* buffer)
{
    return gsmart2or4null(buffer);
}

#define BAS_SEQ_GETS(WIDTH)                                                                        \
    /* 1: idle + walk. */                                                                          \
    static bool bas_idle_walk_##WIDTH##_get(                                                       \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        BAS_DEF(record)->idle_seq_id = bas_seq_##WIDTH(buffer);                                    \
        BAS_DEF(record)->walk_seq_id = bas_seq_##WIDTH(buffer);                                    \
        return true;                                                                               \
    }                                                                                              \
    /* 2..9 crawl/run variants, 38/39 idle left/right, 46..51: consumed. */                        \
    static bool bas_seq_skip_##WIDTH##_get(                                                        \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)record;                                                                              \
        (void)state;                                                                               \
        (void)bas_seq_##WIDTH(buffer);                                                             \
        return true;                                                                               \
    }                                                                                              \
    static bool bas_walk_back_##WIDTH##_get(                                                       \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        BAS_DEF(record)->walk_back_seq_id = bas_seq_##WIDTH(buffer);                               \
        return true;                                                                               \
    }                                                                                              \
    static bool bas_walk_left_##WIDTH##_get(                                                       \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        BAS_DEF(record)->walk_left_seq_id = bas_seq_##WIDTH(buffer);                               \
        return true;                                                                               \
    }                                                                                              \
    static bool bas_walk_right_##WIDTH##_get(                                                      \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        BAS_DEF(record)->walk_right_seq_id = bas_seq_##WIDTH(buffer);                              \
        return true;                                                                               \
    }                                                                                              \
    /* 52: u8 count of (seq, u8). */                                                               \
    static bool bas_seq_list_##WIDTH##_get(                                                        \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)record;                                                                              \
        (void)state;                                                                               \
        int count = g1(buffer);                                                                    \
        for( int i = 0; i < count; i++ )                                                           \
        {                                                                                          \
            (void)bas_seq_##WIDTH(buffer);                                                         \
            (void)g1(buffer);                                                                      \
        }                                                                                          \
        return true;                                                                               \
    }

BAS_SEQ_GETS(u16)
BAS_SEQ_GETS(bs)

#undef BAS_SEQ_GETS

/* ---- payloads with no sequence reference (both forms) -------------------- */

/* Consume a fixed run of u8/u16 fields: the opcode's whole payload. */
#define BAS_SKIP(NAME, ...)                                                                        \
    static bool bas_skip_##NAME##_get(                                                             \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)record;                                                                              \
        (void)state;                                                                               \
        __VA_ARGS__;                                                                               \
        return true;                                                                               \
    }

BAS_SKIP(u8, (void)g1(buffer))
BAS_SKIP(u16, (void)g2_12(buffer))
BAS_SKIP(u8_u8, (void)g1(buffer); (void)g1(buffer))
BAS_SKIP(u8_u16, (void)g1(buffer); (void)g2_12(buffer))
BAS_SKIP(u8_3u16, (void)g1(buffer); (void)g2_12(buffer); (void)g2_12(buffer); (void)g2_12(buffer))
/* 27: body part u8, then six signed shorts. */
BAS_SKIP(u8_6u16, (void)g1(buffer); for( int i = 0; i < 6; i++ ) (void)g2_12(buffer))

#undef BAS_SKIP

/* 28: u8 count of u8. */
static bool
bas_skip_u8_list_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int count = g1(buffer);
    for( int i = 0; i < count; i++ )
        (void)g1(buffer);
    return true;
}

/* 53: a flag with no payload, not stored. */
static bool
bas_skip_flag_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    (void)state;
    return true;
}

/* ---- puts (u16, both forms) ---------------------------------------------- */

static void
bas_idle_walk_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigBas* bas = BAS_CDEF(record);
    if( bas->idle_seq_id < 0 && bas->walk_seq_id < 0 )
        return;
    p1(buffer, row->code);
    p2_12(buffer, bas->idle_seq_id >= 0 ? bas->idle_seq_id : 0xFFFF);
    p2_12(buffer, bas->walk_seq_id >= 0 ? bas->walk_seq_id : 0xFFFF);
}

static void
bas_seq_put(
    struct RSCache_Buffer* buffer,
    int code,
    int value)
{
    if( value < 0 )
        return;
    p1(buffer, code);
    p2_12(buffer, value);
}

static void
bas_walk_back_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    bas_seq_put(buffer, row->code, BAS_CDEF(record)->walk_back_seq_id);
}

static void
bas_walk_left_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    bas_seq_put(buffer, row->code, BAS_CDEF(record)->walk_left_seq_id);
}

static void
bas_walk_right_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    bas_seq_put(buffer, row->code, BAS_CDEF(record)->walk_right_seq_id);
}

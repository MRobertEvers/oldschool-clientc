#ifndef RSCACHE_FORMS_PARTS_OPSTREAM_H
#define RSCACHE_FORMS_PARTS_OPSTREAM_H

/*
 * The opcode-stream driver: one loop for every config record that is a
 * sequence of `<code:u8> <payload>` pairs ended by a zero code.
 *
 * A canonical form of such a record (src/forms/README.md) is a TABLE OF ROWS,
 * one per opcode that layout has. A row names the presence field the opcode
 * states and two handlers ("parts"): `get` reads the payload into the record,
 * `put` writes opcode + payload back. Handlers are written once per meaning and
 * listed by every form that has the opcode; an opcode a form does not list is
 * unknown to that form. A form never receives `struct RSCache*`, flags or a
 * version: two layouts are two tables.
 *
 * The rules a form author needs (encode order, hooks, the index, naming) are in
 * src/forms/parts/README.md. In short:
 *
 *  - DECODE is by code: `index[code]` names the row; the driver calls its
 *    `get`, then sets the row's presence bit.
 *  - ENCODE is by table order: rows are visited in the order listed, and the
 *    order IS the byte order today's encoder writes -- not numeric order. A
 *    row with a presence field is put only when that bit is set; a row without
 *    one is always offered to its `put`, which decides from the values.
 *  - The table and its by-code index are generated together from one row list
 *    (RSCACHE_OP_FORM_TABLES), as static const data: no init call, nothing
 *    built at run time, safe on any thread.
 */

#include "../../rsbuffer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** `RSCache_OpRow.field` of a row that states no presence field. */
#define RSCACHE_OP_NO_FIELD (-1)
/** `RSCache_OpForm.presence_offset` of a record with no `struct RSCache_Presence`. */
#define RSCACHE_OP_NO_PRESENCE (-1)
/** Scratch words a form's handlers may share across one decode. */
#define RSCACHE_OP_SCRATCH_WORDS 8

/** Why a decode stopped. */
enum RSCache_OpEnd
{
    /** Read the zero code. */
    RSCACHE_OP_END_TERMINATOR = 0,
    /** Ran out of bytes before a zero code: the record is truncated (every
     *  record ends in one). The cursor is back where the record began. */
    RSCACHE_OP_END_EXHAUSTED,
    /** Read a code the form does not list, and its `unknown` hook (if any)
     *  declined to skip it. The cursor is just past that code byte. */
    RSCACHE_OP_END_UNKNOWN,
    /** A row's `get` returned false (malformed payload). The cursor is wherever
     *  that handler left it. */
    RSCACHE_OP_END_REJECTED,
    /** A payload read ran past the end of the buffer (it latched `short_read`,
     *  rsbuffer.h "Short reads"): the record is truncated. The cursor is back
     *  where the record began. (D1: the loop used to carry on reading from the
     *  unmoved cursor, so a truncated record could reach a 0 and end as
     *  TERMINATOR with misread values.) */
    RSCACHE_OP_END_SHORT_READ,
};

struct RSCache_OpForm;
struct RSCache_OpRow;

/**
 * What one decode carries from opcode to opcode.
 *
 * Owned by the driver for the length of one `RSCache_OpStreamDecode`, zeroed at
 * its start, and handed to every `get`, `unknown` and `finish` of that decode.
 * A form never keeps decode state in statics (the client decodes on worker
 * threads): state that must survive between opcodes goes here.
 */
struct RSCache_OpState
{
    const struct RSCache_OpForm* form;
    /** The row being decoded (NULL in `unknown` and `finish`). */
    const struct RSCache_OpRow* row;
    /** The code being decoded, or the last one read when in `finish`. */
    int code;
    /** The previously decoded code in this record, or -1 before the first. */
    int prev_code;
    /** Offset of the current code byte in the buffer. */
    uint32_t code_offset;
    /** Set by the driver before `finish`. */
    enum RSCache_OpEnd end;
    /** Cross-opcode accumulators for the form's handlers (e.g. lists committed
     *  to the record in `finish`). Zeroed per decode; meaning is the form's. */
    intptr_t scratch[RSCACHE_OP_SCRATCH_WORDS];
};

/**
 * One opcode of one layout.
 *
 * `get`: read the payload (the code byte is already consumed) into `record`.
 * Return true when handled; false rejects the record (RSCACHE_OP_END_REJECTED).
 * A short read is not a rejection: the buffer latches it (rsbuffer.h, "Short
 * reads") and the driver, which checks the latch after every row, ends the
 * record RSCACHE_OP_END_SHORT_READ.
 *
 * `put`: write this row's opcode(s) and payload for `record`, or nothing. It
 * normally writes `row->code` once; it may write it several times (a list the
 * stream states one entry per opcode) or write the opcodes of other,
 * decode-only rows when today's encoder emits a group interleaved (see
 * src/forms/parts/README.md, "Encode order"). NULL: the row is decode-only.
 */
struct RSCache_OpRow
{
    uint8_t code;
    /** Presence field this opcode states, or RSCACHE_OP_NO_FIELD. */
    int16_t field;
    bool (*get)(void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state);
    void (*put)(const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row);
};

/**
 * One layout of one record type. Declare with RSCACHE_OP_FORM_TABLES and
 * RSCACHE_OP_FORM_ROWS; every hook is per form, never switched on flags.
 */
struct RSCache_OpForm
{
    /** "seq_osrs_v3": the form's file and symbol name. */
    const char* name;
    /** Rows in ENCODE order. */
    const struct RSCache_OpRow* rows;
    int row_count;
    /** [256]: 0 for a code the form does not decode, else row index + 1. */
    const uint8_t* index;

    /** sizeof the record struct, so a caller can check it has the right form. */
    size_t record_size;
    /** offsetof the record's `struct RSCache_Presence`, or RSCACHE_OP_NO_PRESENCE. */
    int presence_offset;

    /** Bring the record to the type's defaults before the first opcode. NULL:
     *  the record is decoded as the caller left it. */
    void (*record_init)(void* record);
    /**
     * A code the form does not list. Return true to carry on as if it had no
     * payload, false to stop (RSCACHE_OP_END_UNKNOWN). NULL stops silently.
     * Today's decoders differ here per type -- some log and skip, most stop --
     * and the form reproduces its type's choice.
     */
    bool (*unknown)(void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state);
    /**
     * After the loop, whatever ended it (`state->end`): derived fields, defaults
     * that depend on what was or was not stated, `_consumed` reporting. NULL:
     * nothing to do.
     */
    void (*finish)(void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpState* state);
    /** Refuse a record the layout cannot carry: false makes Encode write
     *  nothing and return 0. NULL: every record is writable. */
    bool (*encode_check)(const void* record);
};

/**
 * Decode one record from `buffer`'s position: `record_init`, then
 * `<code> <payload>` until a zero code, the end of the buffer, an unknown code
 * the form will not skip, a rejecting `get`, or a read that runs past the end;
 * then `finish`. Returns why it stopped; bytes consumed are `buffer->position`'s
 * advance.
 *
 * A TRUNCATED record (EXHAUSTED: no zero code before the end; SHORT_READ: a
 * payload ran past the end) consumes nothing: the cursor goes back to where
 * the record began before `finish` runs, so a `_consumed` the finish takes
 * from it is short of any non-empty input, and a public decode that returns a
 * record or NULL returns NULL for anything but TERMINATOR. (An empty input
 * cannot be told from an empty record by `_consumed`: 0 of 0.) The short-read
 * latch is judged per record -- it is cleared for the decode and restored,
 * ORed with this record's, after -- and stays set when this record ran short.
 */
enum RSCache_OpEnd
RSCache_OpStreamDecode(
    const struct RSCache_OpForm* form,
    void* record,
    struct RSCache_Buffer* buffer);

/** Zero `state` for a decode of `form` (what RSCache_OpStreamDecode does). */
void
RSCache_OpStateInit(
    struct RSCache_OpState* state,
    const struct RSCache_OpForm* form);

/**
 * Decode ONE opcode whose code byte the caller has already read: the per-opcode
 * entry point (`struct RSCache_OpcodeCodec::decode_op`, a server record that
 * delegates its client band). Sets the presence bit on success. Returns false
 * for a code the form does not list (the `unknown` hook is NOT consulted: the
 * caller owns the loop), a rejecting `get`, or a payload that ran past the end
 * of the buffer (the latch stays set). No `record_init`, no `finish`.
 */
bool
RSCache_OpStreamDecodeOp(
    const struct RSCache_OpForm* form,
    void* record,
    int code,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state);

/**
 * Encode `record` at `buffer`'s position: `encode_check`, every row's `put` in
 * table order (gated on its presence bit when it has a field), then the zero
 * code. Returns bytes written; 0 when `encode_check` refused, or when a value
 * a put would write does not fit its writer (D3: the record is first written
 * into a fits probe, rsbuffer.h "Writers", so the writers' range asserts
 * never fire for a record Encode accepts).
 *
 * Capacity is the buffer's: a borrowed buffer asserts on overflow (rsbuffer.h),
 * so a caller that promises "0 when it does not fit" checks its bound first.
 */
uint32_t
RSCache_OpStreamEncode(
    const struct RSCache_OpForm* form,
    const void* record,
    struct RSCache_Buffer* buffer);

/** The row that decodes `code`, or NULL when the form does not list it. */
const struct RSCache_OpRow*
RSCache_OpFormRow(
    const struct RSCache_OpForm* form,
    int code);

/**
 * Check a form's tables agree with each other: every indexed code names a row
 * with that code and a `get`; every row with a `get` is the one its code
 * indexes; no row has code 0; fields are in range and only on a record with
 * presence. For tests: prints the first problem to stderr and returns false.
 */
bool
RSCache_OpFormVerify(const struct RSCache_OpForm* form);

/* ---- declaring a form ------------------------------------------------------
 *
 * A form's rows are written ONCE, as an X-list, and expanded three times: an
 * enum numbering the rows, the rows array in encode order, and the [256]
 * by-code index. All three are static const data.
 *
 *     #define SEQ_OSRS_V3_ROWS(F, ROW, PUT)                                     \
 *         ROW(F, 1, RSCACHE_SEQ_FIELD_FRAMES, seq_frames_get, seq_frames_put)    \
 *         ROW(F, 100, RSCACHE_OP_NO_FIELD, seq_blend_get, NULL)                  \
 *         ...
 *     RSCACHE_OP_FORM_TABLES(seq_osrs_v3, SEQ_OSRS_V3_ROWS)
 *
 *     const struct RSCache_OpForm seq_osrs_v3 = {
 *         .name = "seq_osrs_v3",
 *         RSCACHE_OP_FORM_ROWS(seq_osrs_v3),
 *         .record_size = sizeof(struct RSCache_Dat2ConfigSequence),
 *         ...
 *     };
 *
 * `ROW(F, code, field, get, put)` decodes `code` and is put at its position.
 * `PUT(F, code, field, put)` is an encode-only row: not in the index, so it may
 * repeat a code a ROW decodes, for the rare encoder that writes one opcode at
 * two positions depending on the record.
 *
 * `code` must be a plain integer literal (it is pasted into an enumerator
 * name). A code listed by two ROWs is a compile error (duplicate enumerator),
 * which is how a table can never decode one code two ways.
 */

#define RSCACHE_OPX_ENUM_ROW_(F, code, field, get, put) F##__op_##code,
#define RSCACHE_OPX_ENUM_PUT_(F, code, field, put) F##__put_##code,
#define RSCACHE_OPX_DATA_ROW_(F, code, field, get, put) { (code), (field), (get), (put) },
#define RSCACHE_OPX_DATA_PUT_(F, code, field, put) { (code), (field), NULL, (put) },
#define RSCACHE_OPX_INDEX_ROW_(F, code, field, get, put) [(code)] = (uint8_t)(F##__op_##code + 1),
#define RSCACHE_OPX_INDEX_PUT_(F, code, field, put)

#define RSCACHE_OP_FORM_TABLES(F, LIST)                                                            \
    enum                                                                                           \
    {                                                                                              \
        LIST(F, RSCACHE_OPX_ENUM_ROW_, RSCACHE_OPX_ENUM_PUT_) F##__row_count                       \
    };                                                                                             \
    _Static_assert(F##__row_count <= 255, #F ": a form holds at most 255 rows");                   \
    static const struct RSCache_OpRow F##__rows[] = { LIST(                                        \
        F, RSCACHE_OPX_DATA_ROW_, RSCACHE_OPX_DATA_PUT_) };                                        \
    static const uint8_t F##__index[256] = { LIST(F, RSCACHE_OPX_INDEX_ROW_, RSCACHE_OPX_INDEX_PUT_) };

#define RSCACHE_OP_FORM_ROWS(F) .rows = F##__rows, .row_count = F##__row_count, .index = F##__index

/*
 * A form derived from another by ONE code's get and put: the rows of `LIST`
 * in its order, with code `CODE`'s ROW reading `GET` and writing `PUTFN`
 * instead. For a layout that differs from its base in one field's width (a
 * param key of 4 bytes, opcode 249) without copying the base's rows:
 *
 *     #define OBJ_OSRS_PARAM_V1_ROWS(F, ROW, PUT)                                   \
 *         RSCACHE_OP_ROWS_REPLACE(OBJ_OSRS_V5_ROWS, F, ROW, PUT, 249,               \
 *                                 obj_params_u32_get, obj_params_u32_put)
 *     RSCACHE_OP_FORM_TABLES(obj_osrs_param_v1, OBJ_OSRS_PARAM_V1_ROWS)
 *
 * PUT rows (encode-only) pass through unchanged. Not nestable: a form two
 * replacements away from its base states its own list.
 */
#define RSCACHE_OP_ROWS_REPLACE(LIST, F, ROW, PUT, CODE, GET, PUTFN)                               \
    LIST((F, ROW, PUT, CODE, GET, PUTFN), RSCACHE_OPX_RR_ROW_, RSCACHE_OPX_RR_PUT_)
#define RSCACHE_OPX_RR_UNPACK_(...) __VA_ARGS__
#define RSCACHE_OPX_RR_CALL_(M, ...) M(__VA_ARGS__)
#define RSCACHE_OPX_RR_ROW_(C, code, field, get, put)                                              \
    RSCACHE_OPX_RR_CALL_(RSCACHE_OPX_RR_ROW2_, RSCACHE_OPX_RR_UNPACK_ C, code, field, get, put)
#define RSCACHE_OPX_RR_ROW2_(F, ROW, PUT, RC, RG, RP, code, field, get, put)                       \
    ROW(F, code, field, ((code) == (RC) ? (RG) : (get)), ((code) == (RC) ? (RP) : (put)))
#define RSCACHE_OPX_RR_PUT_(C, code, field, put)                                                   \
    RSCACHE_OPX_RR_CALL_(RSCACHE_OPX_RR_PUT2_, RSCACHE_OPX_RR_UNPACK_ C, code, field, put)
#define RSCACHE_OPX_RR_PUT2_(F, ROW, PUT, RC, RG, RP, code, field, put) PUT(F, code, field, put)

#endif

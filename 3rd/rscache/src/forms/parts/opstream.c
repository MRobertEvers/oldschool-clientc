#include "opstream.h"

#include "../../rscache_presence.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/*
 * The opcode-stream driver. See opstream.h for the contract and
 * src/forms/parts/README.md for how a form is written against it.
 */

static struct RSCache_Presence*
opstream_presence(
    const struct RSCache_OpForm* form,
    void* record)
{
    assert(form->presence_offset != RSCACHE_OP_NO_PRESENCE);
    return (struct RSCache_Presence*)((uint8_t*)record + form->presence_offset);
}

static const struct RSCache_Presence*
opstream_presence_const(
    const struct RSCache_OpForm* form,
    const void* record)
{
    assert(form->presence_offset != RSCACHE_OP_NO_PRESENCE);
    return (const struct RSCache_Presence*)((const uint8_t*)record + form->presence_offset);
}

void
RSCache_OpStateInit(
    struct RSCache_OpState* state,
    const struct RSCache_OpForm* form)
{
    assert(state);
    assert(form);
    memset(state, 0, sizeof(*state));
    state->form = form;
    state->prev_code = -1;
    state->end = RSCACHE_OP_END_EXHAUSTED;
}

const struct RSCache_OpRow*
RSCache_OpFormRow(
    const struct RSCache_OpForm* form,
    int code)
{
    assert(form);
    assert(code >= 0);
    assert(code < 256);
    int slot = form->index[code];
    return slot ? &form->rows[slot - 1] : NULL;
}

/* Decode the payload of `code` through its row; false when unlisted or the
 * row rejected it. Shared by the loop and the per-opcode entry point. */
static bool
opstream_decode_listed(
    const struct RSCache_OpForm* form,
    const struct RSCache_OpRow* row,
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    state->row = row;
    bool handled = row->get(record, buffer, state);
    state->row = NULL;
    if( !handled )
        return false;
    if( row->field != RSCACHE_OP_NO_FIELD )
        RSCache_PresenceSet(opstream_presence(form, record), row->field);
    return true;
}

enum RSCache_OpEnd
RSCache_OpStreamDecode(
    const struct RSCache_OpForm* form,
    void* record,
    struct RSCache_Buffer* buffer)
{
    assert(form);
    assert(record);
    assert(buffer);

    struct RSCache_OpState state;
    RSCache_OpStateInit(&state, form);

    /* The latch is judged for this record alone (an earlier record's short
     * read must not condemn this one), and restored after (it is sticky). */
    bool was_short = RSCache_BufferShortRead(buffer);
    RSCache_BufferClearShortRead(buffer);
    uint32_t record_start = buffer->position;

    if( form->record_init )
        form->record_init(record);

    /* Every record ends in a zero code; running out of bytes before one is a
     * truncation (EXHAUSTED). The decoders this replaced ended there as if on
     * the zero code, because g1 yields 0 at the end. */
    while( RSCache_BufferRemaining(buffer) > 0 )
    {
        state.code_offset = buffer->position;
        int code = g1(buffer);
        state.code = code;
        if( code == 0 )
        {
            state.end = RSCACHE_OP_END_TERMINATOR;
            break;
        }

        const struct RSCache_OpRow* row = RSCache_OpFormRow(form, code);
        if( !row )
        {
            /* The width of an unknown payload is unknowable: skipping it is the
             * form's explicit choice (its type always did), never the driver's. */
            if( form->unknown && form->unknown(record, buffer, &state) )
            {
                if( RSCache_BufferShortRead(buffer) )
                {
                    state.end = RSCACHE_OP_END_SHORT_READ;
                    break;
                }
                state.prev_code = code;
                continue;
            }
            state.end = RSCACHE_OP_END_UNKNOWN;
            break;
        }

        bool handled = opstream_decode_listed(form, row, record, buffer, &state);
        /* D1: a payload that ran short latched without advancing; reading on
         * from the unmoved cursor could reach a 0 and "complete" the record
         * from misread bytes. What the row read stays as read (and stated),
         * so a failed record still re-encodes to itself. */
        if( RSCache_BufferShortRead(buffer) )
        {
            state.end = RSCACHE_OP_END_SHORT_READ;
            break;
        }
        if( !handled )
        {
            state.end = RSCACHE_OP_END_REJECTED;
            break;
        }
        state.prev_code = code;
    }

    /* A truncated record consumes nothing (opstream.h). */
    if( state.end == RSCACHE_OP_END_EXHAUSTED || state.end == RSCACHE_OP_END_SHORT_READ )
        buffer->position = record_start;
    if( state.end == RSCACHE_OP_END_SHORT_READ || was_short )
        buffer->short_read = true;

    if( form->finish )
        form->finish(record, buffer, &state);
    return state.end;
}

bool
RSCache_OpStreamDecodeOp(
    const struct RSCache_OpForm* form,
    void* record,
    int code,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    assert(form);
    assert(record);
    assert(buffer);
    assert(state);
    assert(state->form == form);

    const struct RSCache_OpRow* row = RSCache_OpFormRow(form, code);
    if( !row )
        return false;

    state->code = code;
    state->code_offset = buffer->position ? buffer->position - 1 : 0;
    bool was_short = RSCache_BufferShortRead(buffer);
    if( !opstream_decode_listed(form, row, record, buffer, state) )
        return false;
    /* D1: a payload that ran past the end is not decoded (the latch stays). */
    if( !was_short && RSCache_BufferShortRead(buffer) )
        return false;
    state->prev_code = code;
    return true;
}

/* Every row's put in table order, then the zero code. */
static void
opstream_put_rows(
    const struct RSCache_OpForm* form,
    const void* record,
    struct RSCache_Buffer* buffer)
{
    for( int i = 0; i < form->row_count; i++ )
    {
        const struct RSCache_OpRow* row = &form->rows[i];
        if( !row->put )
            continue;
        if( row->field != RSCACHE_OP_NO_FIELD &&
            !RSCache_PresenceHas(opstream_presence_const(form, record), row->field) )
            continue;
        row->put(record, buffer, row);
    }
    p1(buffer, 0);
}

/* Write the record into a fits probe (rsbuffer.h "Writers"): true when every
 * value a put writes fits its writer. */
static bool
opstream_fits(
    const struct RSCache_OpForm* form,
    const void* record)
{
    struct RSCache_Buffer probe;
    RSCache_BufferInitProbe(&probe);
    opstream_put_rows(form, record, &probe);
    bool fits = !RSCache_BufferUnfit(&probe);
    RSCache_BufferRelease(&probe);
    return fits;
}

uint32_t
RSCache_OpStreamEncode(
    const struct RSCache_OpForm* form,
    const void* record,
    struct RSCache_Buffer* buffer)
{
    assert(form);
    assert(record);
    assert(buffer);

    if( form->encode_check && !form->encode_check(record) )
        return 0;
    /* D3: a value a put would cut to its width is a record this layout cannot
     * carry; refuse it before writing anything (the writers assert). */
    if( !opstream_fits(form, record) )
        return 0;

    uint32_t start = buffer->position;
    opstream_put_rows(form, record, buffer);
    return buffer->position - start;
}

bool
RSCache_OpFormVerify(const struct RSCache_OpForm* form)
{
    assert(form);

#define VERIFY_FAIL(...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        fprintf(stderr, "opstream: form %s: ", form->name ? form->name : "?");                     \
        fprintf(stderr, __VA_ARGS__);                                                              \
        fprintf(stderr, "\n");                                                                     \
        return false;                                                                              \
    } while( 0 )

    if( !form->name )
        VERIFY_FAIL("no name");
    if( !form->rows || !form->index )
        VERIFY_FAIL("no rows or no index");
    if( form->row_count <= 0 || form->row_count > 255 )
        VERIFY_FAIL("row_count %d out of range", form->row_count);
    if( form->record_size == 0 )
        VERIFY_FAIL("record_size 0");
    if( form->presence_offset != RSCACHE_OP_NO_PRESENCE &&
        (form->presence_offset < 0 ||
         (size_t)form->presence_offset + sizeof(struct RSCache_Presence) > form->record_size) )
        VERIFY_FAIL("presence_offset %d outside the record", form->presence_offset);
    if( form->index[0] != 0 )
        VERIFY_FAIL("code 0 is the terminator, not a row");

    for( int code = 0; code < 256; code++ )
    {
        int slot = form->index[code];
        if( slot == 0 )
            continue;
        if( slot > form->row_count )
            VERIFY_FAIL("code %d indexes row %d of %d", code, slot - 1, form->row_count);
        const struct RSCache_OpRow* row = &form->rows[slot - 1];
        if( row->code != code )
            VERIFY_FAIL("code %d indexes a row for code %d", code, row->code);
        if( !row->get )
            VERIFY_FAIL("code %d indexes a row with no get", code);
    }

    for( int i = 0; i < form->row_count; i++ )
    {
        const struct RSCache_OpRow* row = &form->rows[i];
        if( row->code == 0 )
            VERIFY_FAIL("row %d has code 0", i);
        if( !row->get && !row->put )
            VERIFY_FAIL("row %d (code %d) has neither get nor put", i, row->code);
        if( row->get && form->index[row->code] != i + 1 )
            VERIFY_FAIL("row %d (code %d) decodes but is not the row its code indexes", i, row->code);
        if( row->field != RSCACHE_OP_NO_FIELD )
        {
            if( form->presence_offset == RSCACHE_OP_NO_PRESENCE )
                VERIFY_FAIL("row %d (code %d) states a field on a record with no presence", i, row->code);
            if( row->field < 0 || row->field >= RSCACHE_PRESENCE_MAX_FIELDS )
                VERIFY_FAIL("row %d (code %d) field %d out of range", i, row->code, row->field);
        }
    }

#undef VERIFY_FAIL
    return true;
}

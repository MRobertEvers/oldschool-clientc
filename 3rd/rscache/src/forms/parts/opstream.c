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

    if( form->record_init )
        form->record_init(record);

    /* Exhausting the buffer ends the record exactly as a zero code would have:
     * every decoder this replaces either tested the cursor before the code or
     * read the code with g1, which yields 0 at the end. */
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
                state.prev_code = code;
                continue;
            }
            state.end = RSCACHE_OP_END_UNKNOWN;
            break;
        }

        if( !opstream_decode_listed(form, row, record, buffer, &state) )
        {
            state.end = RSCACHE_OP_END_REJECTED;
            break;
        }
        state.prev_code = code;
    }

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
    if( !opstream_decode_listed(form, row, record, buffer, state) )
        return false;
    state->prev_code = code;
    return true;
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

    uint32_t start = buffer->position;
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

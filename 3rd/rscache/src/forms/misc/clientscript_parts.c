/*
 * Clientscripts: the body reader and writer every form shares
 * (clientscript_forms.h). Moved from src/datatypes/clientscript.c, with the
 * trailer's revision-dependent counts handed to the form.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "clientscript_forms.h"

#include "../../datatypes/clientscript.h"
#include "../../datatypes/cs2_opcode_decode.h"
#include "../../rsbuffer.h"
#include "../../rscache_alloc.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define RSCACHE_CS2_OP_RETURN 21
#define RSCACHE_CS2_OP_POP_INT_DISCARD 38
#define RSCACHE_CS2_OP_POP_STRING_DISCARD 39
/* 51/52 (varc long) and 66-73 (long load/store/cmp) are INT32 in the
 * generated operand-kind table — no special-case width handling needed. */
#define RSCACHE_CS2_OP_PUSH_CONSTANT_LONG 61
#define RSCACHE_CS2_OP_POP_LONG_DISCARD 62
#define RSCACHE_CS2_OP_PUSH_NULL 63

enum ClientScriptFooter
{
    CLIENTSCRIPT_FOOTER_V1 = 14,
    CLIENTSCRIPT_FOOTER_V2 = 18,
};

static int
clientscript_trailer_len_get(
    const uint8_t* data,
    int size,
    int pos)
{
    if( pos < 0 || pos + 1 >= size )
        return 0;
    return ((int)data[pos] << 8) | (int)data[pos + 1];
}

static bool
clientscript_operand_uses_int8(int opcode)
{
    return opcode >= 100 || opcode == RSCACHE_CS2_OP_RETURN ||
           opcode == RSCACHE_CS2_OP_POP_INT_DISCARD ||
           opcode == RSCACHE_CS2_OP_POP_STRING_DISCARD ||
           opcode == RSCACHE_CS2_OP_POP_LONG_DISCARD || opcode == RSCACHE_CS2_OP_PUSH_NULL;
}

enum RSCache_ClientScriptOperand
RSCache_ClientScriptOperandOf(int opcode)
{
    if( opcode == RSCACHE_CS2_OP_PUSH_CONSTANT_LONG )
        return RSCACHE_CLIENTSCRIPT_OPERAND_INT64;
    if( clientscript_operand_uses_int8(opcode) )
        return RSCACHE_CLIENTSCRIPT_OPERAND_INT8;
    switch( rscache_cs2_opcode_operand_kind(opcode) )
    {
    case RSCACHE_CS2_OPERAND_STRING:
        return RSCACHE_CLIENTSCRIPT_OPERAND_STRING;
    case RSCACHE_CS2_OPERAND_INT8:
        return RSCACHE_CLIENTSCRIPT_OPERAND_INT8;
    case RSCACHE_CS2_OPERAND_NONE:
        return RSCACHE_CLIENTSCRIPT_OPERAND_NONE;
    case RSCACHE_CS2_OPERAND_INT32:
        break;
    }
    /* Long-stack ops 51/52/66-73 are INT32 in the operand-kind table. */
    return RSCACHE_CLIENTSCRIPT_OPERAND_INT32;
}

static void
clientscript_operand_get(
    struct RSCache_Buffer* body,
    int opcode,
    int op_index,
    struct RSCache_CS2_Script* script)
{
    /* The arrays are zeroed: an operand that is not an int leaves its int 0. */
    switch( RSCache_ClientScriptOperandOf(opcode) )
    {
    case RSCACHE_CLIENTSCRIPT_OPERAND_INT64:
        script->long_operands[op_index] = RSCache_BufferG8_12345678(body);
        break;
    case RSCACHE_CLIENTSCRIPT_OPERAND_STRING:
        script->string_operands[op_index] = RSCache_BufferGjstr(body);
        break;
    case RSCACHE_CLIENTSCRIPT_OPERAND_INT8:
        script->int_operands[op_index] = (int)RSCache_BufferG1s(body);
        break;
    case RSCACHE_CLIENTSCRIPT_OPERAND_INT32:
        script->int_operands[op_index] = RSCache_BufferG4_1234(body);
        break;
    case RSCACHE_CLIENTSCRIPT_OPERAND_NONE:
    case RSCACHE_CLIENTSCRIPT_OPERAND_COUNT:
        break;
    }
}

static bool
clientscript_body_get(
    const uint8_t* data,
    int data_size,
    int trailer_pos,
    int op_count,
    struct RSCache_CS2_Script* script)
{
    struct RSCache_Buffer body;
    RSCache_BufferInit(&body, (uint8_t*)data, (uint32_t)data_size);
    script->signature = RSCache_BufferGjstr(&body);

    int op = 0;
    while( body.position < (uint32_t)trailer_pos && op < op_count )
    {
        int opcode = (int)RSCache_BufferG2_12(&body);
        script->opcodes[op] = (uint16_t)opcode;
        clientscript_operand_get(&body, opcode, op, script);
        op++;
    }

    return !body.short_read && op == op_count && body.position == (uint32_t)trailer_pos;
}

static struct RSCache_ClientScript*
clientscript_get(
    const struct RSCache_ClientScriptForm* form,
    int script_id,
    const uint8_t* data,
    int data_size)
{
    int trailer_len = clientscript_trailer_len_get(data, data_size, data_size - 2);
    int trailer_pos = data_size - form->footer_size - trailer_len;
    if( trailer_pos < 1 || trailer_pos > data_size )
        return NULL;

    struct RSCache_Buffer trailer;
    RSCache_BufferInit(&trailer, (uint8_t*)data + trailer_pos, (uint32_t)(data_size - trailer_pos));

    struct RSCache_ClientScriptCounts counts = { 0 };
    form->counts_get(&trailer, &counts);
    int op_count = counts.op_count;
    int switch_table_count = counts.switch_table_count;
    if( switch_table_count < 0 )
        return NULL;
    if( op_count <= 0 || op_count > 65536 )
        return NULL;

    struct RSCache_ClientScript* out = RSCACHE_CALLOC(1, sizeof(*out));
    assert(out);

    struct RSCache_CS2_Script* script = &out->script;
    RSCache_CS2_ScriptInit(script);
    script->script_id = script_id;
    script->local_int_count = counts.local_int_count;
    script->local_string_count = counts.local_string_count;
    script->local_long_count = counts.local_long_count;
    script->int_argument_count = counts.int_argument_count;
    script->string_argument_count = counts.string_argument_count;
    script->long_argument_count = counts.long_argument_count;
    script->op_count = op_count;

    RSCache_CS2_ScriptAllocSwitches(script, switch_table_count);

    for( int s = 0; s < switch_table_count; s++ )
    {
        int case_count = (int)RSCache_BufferG2_12(&trailer);
        /* Bounded by what is actually left in the trailer rather than by a
         * fixed ceiling: a case is 8 bytes, so a count that could not fit is
         * a corrupt header, and any count that fits is legitimate. Real
         * scripts run to hundreds of cases and dozens of tables. */
        int bytes_remaining = (int)(trailer.size - trailer.position);
        if( case_count < 0 || case_count > bytes_remaining / 8 )
        {
            RSCache_ClientScriptFree(out);
            return NULL;
        }
        RSCache_CS2_ScriptAllocSwitchCases(script, s, case_count);
        for( int c = 0; c < case_count; c++ )
        {
            script->switch_tables[s].cases[c].key = RSCache_BufferG4_1234(&trailer);
            script->switch_tables[s].cases[c].target_pc = RSCache_BufferG4_1234(&trailer);
        }
    }

    /* K1: the trailer is consumed exactly -- counts, switch tables, then the
     * u16 trailer length and nothing else. Its length places the trailer from
     * the end, so a script of the other form (whose footer is 4 bytes longer
     * or shorter) reads its counts from the wrong offset; this is what keeps
     * that from parsing by chance as well as from latching zeros past the
     * end of a short trailer. */
    if( trailer.short_read || trailer.position + 2 != trailer.size )
    {
        RSCache_ClientScriptFree(out);
        return NULL;
    }

    script->opcodes = RSCACHE_CALLOC((size_t)op_count, sizeof(uint16_t));
    script->int_operands = RSCACHE_CALLOC((size_t)op_count, sizeof(int));
    script->long_operands = RSCACHE_CALLOC((size_t)op_count, sizeof(int64_t));
    script->string_operands = RSCACHE_CALLOC((size_t)op_count, sizeof(char*));
    assert(script->opcodes);
    assert(script->int_operands);
    assert(script->long_operands);
    assert(script->string_operands);

    if( !clientscript_body_get(data, data_size, trailer_pos, op_count, script) )
    {
        RSCache_ClientScriptFree(out);
        return NULL;
    }

    script->op_count = op_count;
    return out;
}

/* Bytes the switch tables occupy on the wire. */
static int
clientscript_switch_bytes(const struct RSCache_CS2_Script* script)
{
    int total = 0;
    for( int i = 0; i < script->switch_table_count; i++ )
        total += 2 + script->switch_tables[i].case_count * 8;
    return total;
}

static void
clientscript_operand_put(
    struct RSCache_Buffer* body,
    int opcode,
    int op_index,
    const struct RSCache_CS2_Script* script)
{
    switch( RSCache_ClientScriptOperandOf(opcode) )
    {
    case RSCACHE_CLIENTSCRIPT_OPERAND_INT64:
        p8_12345678(body, script->long_operands ? script->long_operands[op_index] : 0);
        break;
    case RSCACHE_CLIENTSCRIPT_OPERAND_STRING:
        pjstr(
            body,
            script->string_operands[op_index] ? script->string_operands[op_index] : "");
        break;
    case RSCACHE_CLIENTSCRIPT_OPERAND_INT8:
        p1s(body, script->int_operands[op_index]);
        break;
    case RSCACHE_CLIENTSCRIPT_OPERAND_INT32:
        p4_1234(body, script->int_operands[op_index]);
        break;
    case RSCACHE_CLIENTSCRIPT_OPERAND_NONE:
    case RSCACHE_CLIENTSCRIPT_OPERAND_COUNT:
        break;
    }
}

/* The whole script into `buffer`, sized by the caller to
 * RSCache_ClientScriptEncodeBound. v1 and v2 carry every script. */
static bool
clientscript_put(
    const struct RSCache_ClientScriptForm* form,
    const struct RSCache_CS2_Script* cs2,
    struct RSCache_Buffer* buffer)
{
    pjstr(buffer, cs2->signature ? cs2->signature : "");

    for( int i = 0; i < cs2->op_count; i++ )
    {
        int opcode = (int)cs2->opcodes[i];
        p2_12(buffer, opcode);
        clientscript_operand_put(buffer, opcode, i, cs2);
    }

    /* Fixed trailer fields: the form's. */
    form->counts_put(buffer, cs2);

    for( int i = 0; i < cs2->switch_table_count; i++ )
    {
        const struct RSCache_CS2_ScriptSwitch* table = &cs2->switch_tables[i];
        p2_12(buffer, table->case_count);
        for( int c = 0; c < table->case_count; c++ )
        {
            p4_1234(buffer, table->cases[c].key);
            p4_1234(buffer, table->cases[c].target_pc);
        }
    }

    /*
     * The trailing length. The decoder locates the trailer with
     *   trailer_pos = data_size - footer_size - trailer_len
     * which only works if trailer_len is the switch-table byte count **plus one**.
     * Measured across every script in cache.osrs230, with and without switches:
     * S=0 -> 1, S=50 -> 51, S=92 -> 93, S=162 -> 163, S=192 -> 193, S=418 -> 419.
     * The +1 is the switch-count byte, which the footer size does not cover.
     */
    p2_12(buffer, clientscript_switch_bytes(cs2) + 1);
    return true;
}

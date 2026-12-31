/*
 * clientscript_launch_v1: the OldSchool launch build's container (revision 1,
 * February 2013; the launch client's ClientScript.get). See
 * clientscript_forms.h.
 *
 *   [0]          NUL-terminated signature
 *   [after sig]  per op a u16 opcode, then its operand by the launch rule:
 *                opcode 3 a NUL-terminated string; opcodes >= 100 and
 *                21 / 38 / 39 an unsigned byte; every other opcode a u32
 *                (61 / 62 / 63 included: there is no long stack)
 *   [size - 12]  u32 op_count, u16 local_int, u16 local_string, u16 int_arg,
 *                u16 string_arg
 *
 * No switch tables, no switch count, no trailing length: the trailer is
 * always the last 12 bytes. Still a validating try like v1 / v2: the body
 * must hold exactly `op_count` ops and end where the trailer begins, so a
 * v1 / v2 script is refused here and a launch script by them (measured on
 * every script of cache.osrs1, test/test_osrs1.c).
 *
 * The encoder refuses (put returns false) a script this layout cannot
 * carry: switch tables, long locals or long arguments, or an operand past
 * its launch width (a byte operand outside 0..255, which a v1 / v2 decode
 * can produce: those read their byte operands signed).
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "clientscript_forms.h"

#include "../../datatypes/clientscript.h"
#include "../../datatypes/cs2_script.h"
#include "../../rsbuffer.h"
#include "../../rscache_alloc.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#define CLIENTSCRIPT_LAUNCH_TRAILER 12
#define CLIENTSCRIPT_LAUNCH_OP_PUSH_CONSTANT_STRING 3

static bool
clientscript_launch_v1_operand_is_byte(int opcode)
{
    return opcode >= 100 || opcode == RSCACHE_CS2_OP_RETURN ||
           opcode == RSCACHE_CS2_OP_POP_INT_DISCARD ||
           opcode == RSCACHE_CS2_OP_POP_STRING_DISCARD;
}

static void
clientscript_launch_v1_counts_get(
    struct RSCache_Buffer* trailer,
    struct RSCache_ClientScriptCounts* out)
{
    out->op_count = RSCache_BufferG4_1234(trailer);
    out->local_int_count = (int)RSCache_BufferG2_12(trailer);
    out->local_string_count = (int)RSCache_BufferG2_12(trailer);
    out->local_long_count = 0;
    out->int_argument_count = (int)RSCache_BufferG2_12(trailer);
    out->string_argument_count = (int)RSCache_BufferG2_12(trailer);
    out->long_argument_count = 0;
    out->switch_table_count = 0;
}

static void
clientscript_launch_v1_counts_put(
    struct RSCache_Buffer* buffer,
    const struct RSCache_CS2_Script* script)
{
    p4_1234(buffer, script->op_count);
    p2_12(buffer, script->local_int_count);
    p2_12(buffer, script->local_string_count);
    p2_12(buffer, script->int_argument_count);
    p2_12(buffer, script->string_argument_count);
}

static struct RSCache_ClientScript*
clientscript_launch_v1_get(
    const struct RSCache_ClientScriptForm* form,
    int script_id,
    const uint8_t* data,
    int data_size)
{
    int trailer_pos = data_size - CLIENTSCRIPT_LAUNCH_TRAILER;
    if( trailer_pos < 1 )
        return NULL;

    struct RSCache_Buffer trailer;
    RSCache_BufferInit(&trailer, (uint8_t*)data + trailer_pos, CLIENTSCRIPT_LAUNCH_TRAILER);
    struct RSCache_ClientScriptCounts counts = { 0 };
    form->counts_get(&trailer, &counts);
    int op_count = counts.op_count;
    /* Every op is at least its two opcode bytes. */
    if( trailer.short_read || op_count <= 0 || op_count > trailer_pos / 2 )
        return NULL;

    struct RSCache_ClientScript* out = RSCACHE_CALLOC(1, sizeof(*out));
    assert(out);

    struct RSCache_CS2_Script* script = &out->script;
    RSCache_CS2_ScriptInit(script);
    script->script_id = script_id;
    script->local_int_count = counts.local_int_count;
    script->local_string_count = counts.local_string_count;
    script->int_argument_count = counts.int_argument_count;
    script->string_argument_count = counts.string_argument_count;
    script->op_count = op_count;

    script->opcodes = RSCACHE_CALLOC((size_t)op_count, sizeof(uint16_t));
    script->int_operands = RSCACHE_CALLOC((size_t)op_count, sizeof(int));
    script->long_operands = RSCACHE_CALLOC((size_t)op_count, sizeof(int64_t));
    script->string_operands = RSCACHE_CALLOC((size_t)op_count, sizeof(char*));
    assert(script->opcodes);
    assert(script->int_operands);
    assert(script->long_operands);
    assert(script->string_operands);

    struct RSCache_Buffer body;
    RSCache_BufferInit(&body, (uint8_t*)data, (uint32_t)data_size);
    script->signature = RSCache_BufferGjstr(&body);

    int op = 0;
    while( body.position < (uint32_t)trailer_pos && op < op_count )
    {
        int opcode = (int)RSCache_BufferG2_12(&body);
        script->opcodes[op] = (uint16_t)opcode;
        if( opcode == CLIENTSCRIPT_LAUNCH_OP_PUSH_CONSTANT_STRING )
            script->string_operands[op] = RSCache_BufferGjstr(&body);
        else if( clientscript_launch_v1_operand_is_byte(opcode) )
            script->int_operands[op] = (int)RSCache_BufferG1(&body);
        else
            script->int_operands[op] = RSCache_BufferG4_1234(&body);
        op++;
    }

    if( body.short_read || op != op_count || body.position != (uint32_t)trailer_pos )
    {
        RSCache_ClientScriptFree(out);
        return NULL;
    }
    return out;
}

static void
clientscript_launch_v1_write(
    const struct RSCache_ClientScriptForm* form,
    const struct RSCache_CS2_Script* cs2,
    struct RSCache_Buffer* buffer)
{
    pjstr(buffer, cs2->signature ? cs2->signature : "");
    for( int i = 0; i < cs2->op_count; i++ )
    {
        int opcode = (int)cs2->opcodes[i];
        p2_12(buffer, opcode);
        if( opcode == CLIENTSCRIPT_LAUNCH_OP_PUSH_CONSTANT_STRING )
            pjstr(
                buffer,
                cs2->string_operands && cs2->string_operands[i] ? cs2->string_operands[i] : "");
        else if( clientscript_launch_v1_operand_is_byte(opcode) )
            p1(buffer, cs2->int_operands[i]);
        else
            p4_1234(buffer, cs2->int_operands[i]);
    }
    form->counts_put(buffer, cs2);
}

static bool
clientscript_launch_v1_put(
    const struct RSCache_ClientScriptForm* form,
    const struct RSCache_CS2_Script* cs2,
    struct RSCache_Buffer* buffer)
{
    if( cs2->switch_table_count != 0 || cs2->local_long_count != 0 ||
        cs2->long_argument_count != 0 )
        return false;

    /* A byte operand or a count past its width: refuse, do not cut it. */
    struct RSCache_Buffer probe;
    RSCache_BufferInitProbe(&probe);
    clientscript_launch_v1_write(form, cs2, &probe);
    bool unfit = RSCache_BufferUnfit(&probe);
    RSCache_BufferRelease(&probe);
    if( unfit )
        return false;

    clientscript_launch_v1_write(form, cs2, buffer);
    return true;
}

const struct RSCache_ClientScriptForm clientscript_launch_v1 = {
    .name = "clientscript_launch_v1",
    .trailer_name = "launch",
    .footer_size = CLIENTSCRIPT_LAUNCH_TRAILER,
    .counts_get = clientscript_launch_v1_counts_get,
    .counts_put = clientscript_launch_v1_counts_put,
    .get = clientscript_launch_v1_get,
    .put = clientscript_launch_v1_put,
};

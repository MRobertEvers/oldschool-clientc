#include "engine/cs2_script_decode.h"

#include "cs2vm2/cs2_opcode.h"
#include "cs2vm2/cs2vm2_str.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <rscache.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* What the wire table holds for one wire id: the instruction it is, and how its
 * operand is stored, in one u16 so that an instruction costs one load. */
#define DECODE_OP_BITS 13
#define DECODE_OP_MASK ((1 << DECODE_OP_BITS) - 1)

_Static_assert(
    CS2_OP_PLAIN_COUNT <= DECODE_OP_MASK,
    "a canonical instruction fits beside its operand kind");
_Static_assert(
    RSCACHE_CLIENTSCRIPT_OPERAND_COUNT <= 1 << (16 - DECODE_OP_BITS),
    "so does the operand kind");

struct CS2ScriptDecoder
{
    struct CS2VM2_Dialect const* dialect;
    int wire_count;
    /* By wire id. An id at or past wire_count is one the dialect does not
     * define (decode_wire). */
    uint16_t wire[];
};

/* What a container holds, from the checking walk. */
struct ScriptCounts
{
    struct RSCache_ClientScriptCounts head;
    int trailer_pos;
    int body_pos;
    int case_count;
    int undefined_count;
    bool has_long;
    /* Every string constant as a CS2VM2_Str, each rounded up to its alignment. */
    size_t strings_size;
};

static uint16_t
decode_wire_pack(
    int op,
    int wire)
{
    if( op < 0 )
        op = CS2_OP_UNDEFINED_WIRE_ID;
    return (uint16_t)(op | (int)RSCache_ClientScriptOperandOf(wire) << DECODE_OP_BITS);
}

static inline uint16_t
decode_wire(
    struct CS2ScriptDecoder const* decoder,
    int wire)
{
    return wire < decoder->wire_count ? decoder->wire[wire] : decode_wire_pack(-1, wire);
}

struct CS2ScriptDecoder*
CS2ScriptDecoder_New(struct CS2VM2_Dialect const* dialect)
{
    struct CS2ScriptDecoder* decoder;
    int wire_count;

    assert(dialect);
    assert(dialect->wire_count > 0);
    /* Sorted by wire id: the last is the largest. */
    wire_count = dialect->wire_to_op[dialect->wire_count - 1].wire + 1;
    decoder = ToriMem_Alloc(
        ToriMem_Script(), sizeof(*decoder) + (size_t)wire_count * sizeof(decoder->wire[0]));
    assert(decoder);
    decoder->dialect = dialect;
    decoder->wire_count = wire_count;
    for( int wire = 0; wire < wire_count; wire++ )
        decoder->wire[wire] = decode_wire_pack(CS2VM2_DialectTranslate(dialect, wire), wire);
    return decoder;
}

void
CS2ScriptDecoder_Free(struct CS2ScriptDecoder* decoder)
{
    ToriMem_Free(ToriMem_Script(), decoder);
}

static inline int
get_u16(uint8_t const* p)
{
    return p[0] << 8 | p[1];
}

static inline int
get_i32(uint8_t const* p)
{
    return (int)((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
                 (uint32_t)p[3]);
}

static inline size_t
align_up(
    size_t size,
    size_t align)
{
    return (size + align - 1u) & ~(align - 1u);
}

static inline size_t
string_constant_size(size_t len)
{
    return align_up(sizeof(struct CS2VM2_Str) + len + 1u, _Alignof(struct CS2VM2_Str));
}

/* The trailer: the form's counts, then the switch tables, then the u16 that
 * placed it, consumed exactly. False when it is not this form's. */
static bool
trailer_measure(
    struct RSCache_ClientScriptForm const* form,
    uint8_t const* data,
    int data_size,
    struct ScriptCounts* out)
{
    struct RSCache_Buffer trailer;

    if( data_size < form->footer_size )
        return false;
    out->trailer_pos = data_size - form->footer_size - get_u16(data + data_size - 2);
    if( out->trailer_pos < 1 )
        return false;

    RSCache_BufferInit(
        &trailer, (uint8_t*)data + out->trailer_pos, (uint32_t)(data_size - out->trailer_pos));
    form->counts_get(&trailer, &out->head);
    if( trailer.short_read || out->head.op_count <= 0 || out->head.op_count > 65536 )
        return false;

    uint8_t const* p = data + out->trailer_pos + trailer.position;
    uint8_t const* const end = data + data_size - 2;
    for( int table = 0; table < out->head.switch_table_count; table++ )
    {
        if( end - p < 2 )
            return false;
        int const cases = get_u16(p);
        p += 2;
        if( cases > (end - p) / 8 )
            return false;
        p += (size_t)cases * 8u;
        out->case_count += cases;
    }
    return p == end;
}

/* The signature and the instructions, up to the trailer and exactly to it. */
static bool
body_measure(
    struct CS2ScriptDecoder const* decoder,
    uint8_t const* data,
    struct ScriptCounts* out)
{
    uint8_t const* const end = data + out->trailer_pos;
    uint8_t const* p = memchr(data, 0, (size_t)out->trailer_pos);

    if( !p )
        return false;
    p++;
    out->body_pos = (int)(p - data);

    for( int pc = 0; pc < out->head.op_count; pc++ )
    {
        if( end - p < 2 )
            return false;
        uint16_t const packed = decode_wire(decoder, get_u16(p));
        int const op = packed & DECODE_OP_MASK;
        int size = 0;

        p += 2;
        out->undefined_count += op == CS2_OP_UNDEFINED_WIRE_ID;
        out->has_long |= op == CS2_OP_PUSH_CONSTANT_LONG;
        switch( (enum RSCache_ClientScriptOperand)(packed >> DECODE_OP_BITS) )
        {
        case RSCACHE_CLIENTSCRIPT_OPERAND_NONE:
        case RSCACHE_CLIENTSCRIPT_OPERAND_COUNT:
            break;
        case RSCACHE_CLIENTSCRIPT_OPERAND_INT8:
            size = 1;
            break;
        case RSCACHE_CLIENTSCRIPT_OPERAND_INT32:
            size = 4;
            break;
        case RSCACHE_CLIENTSCRIPT_OPERAND_INT64:
            size = 8;
            break;
        case RSCACHE_CLIENTSCRIPT_OPERAND_STRING:
        {
            uint8_t const* const nul = memchr(p, 0, (size_t)(end - p));
            if( !nul )
                return false;
            size = (int)(nul - p) + 1;
            out->strings_size += string_constant_size((size_t)(nul - p));
            break;
        }
        }
        if( end - p < size )
            return false;
        p += size;
    }
    return p == end;
}

/* Takes `size` bytes of the block, aligned; NULL while it is only being sized. */
static void*
block_take(
    uint8_t* block,
    size_t* at,
    size_t size,
    size_t align)
{
    *at = align_up(*at, align);
    void* const taken = block ? block + *at : NULL;
    *at += size;
    return taken;
}

/*
 * The script's one block, laid out by falling alignment. The two rows of string
 * pointers come first with the longs, then the ints, then the u16s; the
 * constants' text and the signature are last. `block` NULL only sizes it.
 */
static size_t
block_lay_out(
    struct CS2VM2_Script* script,
    struct ScriptCounts const* counts,
    uint8_t* block,
    struct CS2VM2_ScriptSwitchCase** cases,
    uint8_t** strings)
{
    size_t const ops = (size_t)counts->head.op_count;
    size_t at = 0;

    script->string_constants = block_take(
        block, &at, ops * sizeof(*script->string_constants), _Alignof(struct CS2VM2_Str*));
    script->string_operands =
        block_take(block, &at, ops * sizeof(*script->string_operands), _Alignof(char*));
    if( counts->head.switch_table_count > 0 )
        script->switch_tables = block_take(
            block,
            &at,
            (size_t)counts->head.switch_table_count * sizeof(*script->switch_tables),
            _Alignof(struct CS2VM2_ScriptSwitch));
    if( counts->has_long )
        script->long_operands =
            block_take(block, &at, ops * sizeof(*script->long_operands), _Alignof(int64_t));
    script->int_operands =
        block_take(block, &at, ops * sizeof(*script->int_operands), _Alignof(int));
    *cases = block_take(
        block,
        &at,
        (size_t)counts->case_count * sizeof(**cases),
        _Alignof(struct CS2VM2_ScriptSwitchCase));
    if( counts->undefined_count > 0 )
        script->undefined_wires = block_take(
            block,
            &at,
            (size_t)counts->undefined_count * sizeof(*script->undefined_wires),
            _Alignof(struct CS2VM2_UndefinedWire));
    *strings = block_take(block, &at, counts->strings_size, _Alignof(struct CS2VM2_Str));
    script->opcodes = block_take(block, &at, ops * sizeof(*script->opcodes), _Alignof(uint16_t));
    script->prepared_ops =
        block_take(block, &at, (ops + 1u) * sizeof(*script->prepared_ops), _Alignof(uint16_t));
    script->signature = block_take(block, &at, (size_t)counts->body_pos, 1u);
    return at;
}

/* The instructions, from bytes body_measure has checked. */
static void
body_write(
    struct CS2ScriptDecoder const* decoder,
    struct CS2VM2_Script* script,
    uint8_t const* p,
    uint8_t* strings)
{
    for( int pc = 0; pc < script->op_count; pc++ )
    {
        int const wire = get_u16(p);
        uint16_t const packed = decode_wire(decoder, wire);
        int const op = packed & DECODE_OP_MASK;
        int operand = 0;

        p += 2;
        script->opcodes[pc] = (uint16_t)op;
        if( op == CS2_OP_UNDEFINED_WIRE_ID )
        {
            struct CS2VM2_UndefinedWire* const at =
                &script->undefined_wires[script->undefined_wire_count++];
            at->pc = pc;
            at->wire = (uint16_t)wire;
        }
        switch( (enum RSCache_ClientScriptOperand)(packed >> DECODE_OP_BITS) )
        {
        case RSCACHE_CLIENTSCRIPT_OPERAND_NONE:
        case RSCACHE_CLIENTSCRIPT_OPERAND_COUNT:
            break;
        case RSCACHE_CLIENTSCRIPT_OPERAND_INT8:
            operand = (int8_t)*p;
            p += 1;
            break;
        case RSCACHE_CLIENTSCRIPT_OPERAND_INT32:
            operand = get_i32(p);
            p += 4;
            break;
        case RSCACHE_CLIENTSCRIPT_OPERAND_INT64:
            /* The wire's long constant. A dialect may call that wire id
             * something else, and then nothing reads its operand. */
            if( script->long_operands )
                script->long_operands[pc] =
                    (int64_t)((uint64_t)(uint32_t)get_i32(p) << 32 | (uint32_t)get_i32(p + 4));
            p += 8;
            break;
        case RSCACHE_CLIENTSCRIPT_OPERAND_STRING:
        {
            struct CS2VM2_Str* const constant = (struct CS2VM2_Str*)strings;
            size_t const len = strlen((char const*)p);

            constant->len = (uint32_t)len;
            constant->cap = (uint32_t)len;
            memcpy(constant->text, p, len + 1u);
            script->string_constants[pc] = constant;
            script->string_operands[pc] = constant->text;
            strings += string_constant_size(len);
            p += len + 1u;
            break;
        }
        }
        script->int_operands[pc] = operand;
    }
}

static void
switches_write(
    struct CS2VM2_Script* script,
    uint8_t const* p,
    struct CS2VM2_ScriptSwitchCase* cases)
{
    for( int table = 0; table < script->switch_table_count; table++ )
    {
        int const count = get_u16(p);

        p += 2;
        script->switch_tables[table].case_count = count;
        script->switch_tables[table].cases = count > 0 ? cases : NULL;
        for( int i = 0; i < count; i++, p += 8, cases++ )
        {
            cases->key = get_i32(p);
            cases->target_pc = get_i32(p + 4);
        }
    }
}

static struct CS2VM2_Script*
script_new(
    struct CS2ScriptDecoder const* decoder,
    int script_id,
    uint8_t const* data,
    int data_size,
    struct ScriptCounts const* counts)
{
    struct CS2VM2_ScriptSwitchCase* cases;
    uint8_t* strings;
    struct CS2VM2_Script* script = ToriMem_Alloc(ToriMem_Script(), sizeof(*script));

    assert(script);
    CS2VM2_ScriptInit(script);
    size_t const size = block_lay_out(script, counts, NULL, &cases, &strings);
    CS2VM2_ScriptInit(script);
    /* Zeroed: an instruction without a string or a long says so by its row. */
    script->block = ToriMem_Calloc(ToriMem_Script(), 1, size);
    assert(script->block);
    block_lay_out(script, counts, script->block, &cases, &strings);

    script->script_id = script_id;
    script->dialect = decoder->dialect;
    script->local_int_count = counts->head.local_int_count;
    script->local_string_count = counts->head.local_string_count;
    script->local_long_count = counts->head.local_long_count;
    script->int_argument_count = counts->head.int_argument_count;
    script->string_argument_count = counts->head.string_argument_count;
    script->long_argument_count = counts->head.long_argument_count;
    script->op_count = counts->head.op_count;
    script->switch_table_count = counts->head.switch_table_count;

    memcpy(script->signature, data, (size_t)counts->body_pos);
    body_write(decoder, script, data + counts->body_pos, strings);
    /* The tables end where the trailing u16 begins. */
    switches_write(
        script,
        data + data_size - 2 -
            ((size_t)counts->case_count * 8u + (size_t)script->switch_table_count * 2u),
        cases);
    CS2VM2_ScriptPrepare(script);
    return script;
}

struct CS2VM2_Script*
CS2ScriptDecoder_Decode(
    struct CS2ScriptDecoder const* decoder,
    int script_id,
    uint8_t const* data,
    int data_size)
{
    struct RSCache_ClientScriptForm const* const forms[] = { &clientscript_v1, &clientscript_v2 };

    assert(decoder);
    assert(data);
    assert(data_size > 0);
    for( size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); i++ )
    {
        struct ScriptCounts counts = { 0 };
        if( trailer_measure(forms[i], data, data_size, &counts) &&
            body_measure(decoder, data, &counts) )
            return script_new(decoder, script_id, data, data_size, &counts);
    }
    return NULL;
}

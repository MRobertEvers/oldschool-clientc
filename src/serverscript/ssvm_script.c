#include "ssvm_script.h"
#include <assert.h>

#include "ss_opcode.h"
#include "mem/torirs_mem.h"

#include "rsprot_buf.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Errors                                                              */
/* ------------------------------------------------------------------ */

void
SSVM_ErrorClear(struct SSVM_Error* err)
{
    assert(err);
    err->script_id = -1;
    err->offset = -1;
    err->message[0] = '\0';
}

int
SSVM_ErrorSet(
    struct SSVM_Error* err,
    int script_id,
    long offset,
    const char* fmt,
    ...)
{
    va_list args;

    assert(err);

    err->script_id = script_id;
    err->offset = offset;
    va_start(args, fmt);
    vsnprintf(err->message, sizeof(err->message), fmt, args);
    va_end(args);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Decode helpers                                                      */
/* ------------------------------------------------------------------ */

/**
 * Read a NUL-terminated string and hand back an exact-sized copy.
 *
 * rsprot_gjstr borrows the bytes in place; script names, absolute source paths
 * and string operands are all unbounded in principle (the corpus's longest
 * operand is 530 bytes), so the copy is sized from what it found rather than
 * from an arbitrary cap.
 *
 * Returns NULL, with the buffer's error latched, when the terminator is missing.
 */
static char*
read_cstr(struct RsprotBuf* buf)
{
    int32_t length;
    const char* text;
    char* out;

    if( !rsprot_buf_ok(buf) )
        return NULL;

    text = rsprot_gjstr(buf, &length);
    if( !text )
        return NULL;

    out = (char*)ToriMem_Alloc(ToriMem_ServerScripts(), (size_t)length + 1);
    memcpy(out, text, (size_t)length);
    out[length] = '\0';
    return out;
}

/* Zeroed allocation in server:scripts (SSVM_ScriptFree releases it) that
 * latches a flag instead of returning NULL into the caller's face.
 * Every allocation here is sized from a count the decoder has already
 * range-checked, so a failure is genuinely out-of-memory. */
static void*
alloc_zeroed(size_t count, size_t size, int* failed)
{
    void* p;

    if( count == 0 )
        return NULL;
    p = ToriMem_Calloc(ToriMem_ServerScripts(), count, size);
    /* Kept in the signature so the callers need no change; an allocation
     * failure now aborts rather than being reported through it. */
    (void)failed;
    return p;
}

/* ------------------------------------------------------------------ */
/* Decode                                                              */
/* ------------------------------------------------------------------ */

int
SSVM_ScriptDecode(
    int32_t id,
    const uint8_t* data,
    size_t length,
    struct SSVM_Script* out,
    struct SSVM_Error* err)
{
    struct RsprotBuf buf;
    size_t trailer_len;
    size_t trailer_pos;
    int32_t instruction_count;
    int alloc_failed = 0;
    int i;
    int32_t op;

    assert(out);

    memset(out, 0, sizeof(*out));
    out->id = id;
    out->lookup_key = -1;

    if( length < SS_SCRIPT_MIN_BYTES )
        return SSVM_ErrorSet(
            err, id, -1, "script is %zu bytes, minimum is %d", length,
            SS_SCRIPT_MIN_BYTES);
    assert(data);

    rsprot_buf_wrap_read(&buf, data, (int32_t)length);

    /* ---- locate the trailer --------------------------------------- */

    buf.rpos = (int32_t)(length - 2);
    trailer_len = (size_t)rsprot_g2_12(&buf);

    if( trailer_len + SS_SCRIPT_FOOTER_BYTES > length )
        return SSVM_ErrorSet(
            err, id, (long)(length - 2), "trailer length %zu exceeds the script",
            trailer_len);

    trailer_pos = length - trailer_len - SS_SCRIPT_FOOTER_BYTES;
    if( trailer_pos < 1 || trailer_pos >= length )
        return SSVM_ErrorSet(
            err, id, -1, "trailer position %zu is outside a %zu byte script",
            trailer_pos, length);

    /* ---- trailer --------------------------------------------------- */

    buf.rpos = (int32_t)trailer_pos;
    instruction_count = rsprot_g4_1234(&buf);

    /* Range-check BEFORE allocating: a corrupt count would otherwise ask for
     * gigabytes off a four-byte field. */
    if( instruction_count < 0 || instruction_count > SS_MAX_INSTRUCTIONS )
        return SSVM_ErrorSet(
            err, id, (long)trailer_pos, "instruction count %d out of range",
            instruction_count);

    out->int_local_count = (uint16_t)rsprot_g2_12(&buf);
    out->string_local_count = (uint16_t)rsprot_g2_12(&buf);
    out->int_arg_count = (uint16_t)rsprot_g2_12(&buf);
    out->string_arg_count = (uint16_t)rsprot_g2_12(&buf);

    out->switch_table_count = (uint8_t)rsprot_g1(&buf);
    if( out->switch_table_count > SS_MAX_SWITCH_TABLES )
        return SSVM_ErrorSet(
            err, id, (long)buf.rpos, "%u switch tables exceeds the cap of %d",
            out->switch_table_count, SS_MAX_SWITCH_TABLES);

    if( out->switch_table_count )
    {
        out->switch_tables = (struct SSVM_SwitchTable*)alloc_zeroed(
            out->switch_table_count, sizeof(*out->switch_tables), &alloc_failed);
        if( alloc_failed )
            goto oom;
    }

    for( i = 0; i < out->switch_table_count; i++ )
    {
        struct SSVM_SwitchTable* table = &out->switch_tables[i];
        int c;

        table->case_count = (uint16_t)rsprot_g2_12(&buf);
        if( table->case_count > SS_MAX_SWITCH_CASES )
            return SSVM_ErrorSet(
                err, id, (long)buf.rpos, "switch table %d has %u cases, cap is %d",
                i, table->case_count, SS_MAX_SWITCH_CASES);

        table->cases = (struct SSVM_SwitchCase*)alloc_zeroed(
            table->case_count, sizeof(*table->cases), &alloc_failed);
        if( alloc_failed )
            goto oom;

        for( c = 0; c < table->case_count; c++ )
        {
            table->cases[c].key = rsprot_g4_1234(&buf);
            table->cases[c].delta = rsprot_g4_1234(&buf);
        }
    }

    if( !rsprot_buf_ok(&buf) )
        return SSVM_ErrorSet(err, id, (long)buf.rpos, "truncated trailer");

    /* The trailer must consume everything up to the trailing length field. If
     * it stops short, the switch block was misread and every delta in it is
     * suspect. */
    if( (size_t)buf.rpos != length - 2 )
        return SSVM_ErrorSet(
            err, id, (long)buf.rpos, "trailer ended at %zu, expected %zu", (size_t)buf.rpos,
            length - 2);

    /* ---- header ---------------------------------------------------- */

    buf.rpos = 0;
    out->name = read_cstr(&buf);
    out->source_path = read_cstr(&buf);
    out->lookup_key = rsprot_g4_1234(&buf);

    out->param_type_count = (uint8_t)rsprot_g1(&buf);
    if( out->param_type_count > SS_MAX_PARAM_TYPES )
        return SSVM_ErrorSet(
            err, id, (long)buf.rpos, "%u param types exceeds the cap of %d",
            out->param_type_count, SS_MAX_PARAM_TYPES);
    for( i = 0; i < out->param_type_count; i++ )
    {
        /* Unsigned on purpose: NPC_STAT is 254 and AUTOINT is 255, which a
         * signed char turns negative and every later comparison then misses. */
        out->param_types[i] = (uint8_t)rsprot_g1(&buf);
    }

    out->line_count = (uint16_t)rsprot_g2_12(&buf);
    if( out->line_count )
    {
        out->line_pcs =
            (int32_t*)alloc_zeroed(out->line_count, sizeof(int32_t), &alloc_failed);
        out->line_numbers =
            (int32_t*)alloc_zeroed(out->line_count, sizeof(int32_t), &alloc_failed);
        if( alloc_failed )
            goto oom;

        for( i = 0; i < out->line_count; i++ )
        {
            out->line_pcs[i] = rsprot_g4_1234(&buf);
            out->line_numbers[i] = rsprot_g4_1234(&buf);
        }
    }

    if( !rsprot_buf_ok(&buf) || (size_t)buf.rpos > trailer_pos )
        return SSVM_ErrorSet(err, id, (long)buf.rpos, "truncated header");

    /* ---- code ------------------------------------------------------ */

    out->opcodes =
        (uint16_t*)alloc_zeroed((size_t)instruction_count, sizeof(uint16_t), &alloc_failed);
    out->int_operands =
        (int32_t*)alloc_zeroed((size_t)instruction_count, sizeof(int32_t), &alloc_failed);
    out->string_operands =
        (char**)alloc_zeroed((size_t)instruction_count, sizeof(char*), &alloc_failed);
    if( alloc_failed )
        goto oom;

    op = 0;
    while( (size_t)buf.rpos < trailer_pos )
    {
        int opcode;

        if( op >= instruction_count )
            return SSVM_ErrorSet(
                err, id, (long)buf.rpos,
                "code stream holds more than the declared %d instructions",
                instruction_count);

        opcode = rsprot_g2_12(&buf);
        out->opcodes[op] = (uint16_t)opcode;

        if( opcode == SS_OP_PUSH_CONSTANT_STRING )
        {
            out->string_operands[op] = read_cstr(&buf);
            if( !out->string_operands[op] )
                return SSVM_ErrorSet(
                    err, id, (long)buf.rpos, "unterminated string operand at op %d", op);
        }
        else if( ss_is_large_operand(opcode) )
        {
            out->int_operands[op] = rsprot_g4_1234(&buf);
        }
        else
        {
            out->int_operands[op] = rsprot_g1(&buf);
        }
        op++;
    }

    if( !rsprot_buf_ok(&buf) )
        return SSVM_ErrorSet(err, id, (long)buf.rpos, "truncated code stream");

    /* Both of these are the whole reason the decoder is trustworthy. Script
     * bodies are concatenated with no internal length field, so a decode that
     * ends in the wrong place produces a plausible-looking script whose every
     * operand is shifted. */
    if( (size_t)buf.rpos != trailer_pos )
        return SSVM_ErrorSet(
            err, id, (long)buf.rpos, "code ended at %zu, expected %zu", (size_t)buf.rpos,
            trailer_pos);

    if( op != instruction_count )
        return SSVM_ErrorSet(
            err, id, (long)buf.rpos, "decoded %d instructions, trailer declares %d", op,
            instruction_count);

    out->op_count = op;
    return 1;

oom:
    return SSVM_ErrorSet(err, id, -1, "out of memory");
}

/* ------------------------------------------------------------------ */
/* Encode                                                              */
/* ------------------------------------------------------------------ */

int
SSVM_ScriptEncode(
    const struct SSVM_Script* script,
    uint8_t* out,
    size_t capacity,
    size_t* out_length,
    struct SSVM_Error* err)
{
    struct RsprotBuf buf;
    size_t switch_bytes;
    size_t needed;
    int i;

    if( out_length )
        *out_length = 0;

    assert(script);

    /* Size first. Every term is exact rather than a guess, so the sizing pass
     * doubles as a check that the layout below is the layout being described. */
    switch_bytes = 0;
    for( i = 0; i < script->switch_table_count; i++ )
        switch_bytes += 2 + ((size_t)script->switch_tables[i].case_count * 8);

    needed = 0;
    needed += strlen(script->name ? script->name : "") + 1;
    needed += strlen(script->source_path ? script->source_path : "") + 1;
    needed += 4;                              /* lookup_key */
    needed += 1 + script->param_type_count;   /* param types */
    needed += 2 + ((size_t)script->line_count * 8);

    for( i = 0; i < script->op_count; i++ )
    {
        int opcode = script->opcodes[i];

        needed += 2;
        if( opcode == SS_OP_PUSH_CONSTANT_STRING )
            needed += strlen(script->string_operands[i] ? script->string_operands[i] : "") + 1;
        else if( ss_is_large_operand(opcode) )
            needed += 4;
        else
            needed += 1;
    }

    needed += 4 + 2 + 2 + 2 + 2 + 1; /* instruction count, four counts, table count */
    needed += switch_bytes;
    needed += 2; /* trailer_len */

    if( out_length )
        *out_length = needed;
    /* null-sentinel: NULL out: the sizing pass */
    if( !out )
        return 1; /* sizing pass */

    if( capacity < needed )
        return SSVM_ErrorSet(
            err, script->id, -1, "encode needs %zu bytes, buffer holds %zu", needed,
            capacity);

    rsprot_buf_wrap(&buf, out, (int32_t)capacity);

    /* ---- header ---------------------------------------------------- */

    rsprot_pjstr(&buf, script->name ? script->name : "");
    rsprot_pjstr(&buf, script->source_path ? script->source_path : "");
    rsprot_p4_1234(&buf, script->lookup_key);

    rsprot_p1(&buf, script->param_type_count);
    for( i = 0; i < script->param_type_count; i++ )
        rsprot_p1(&buf, script->param_types[i]);

    rsprot_p2_12(&buf, script->line_count);
    for( i = 0; i < script->line_count; i++ )
    {
        rsprot_p4_1234(&buf, script->line_pcs[i]);
        rsprot_p4_1234(&buf, script->line_numbers[i]);
    }

    /* ---- code ------------------------------------------------------ */

    for( i = 0; i < script->op_count; i++ )
    {
        int opcode = script->opcodes[i];

        rsprot_p2_12(&buf, opcode);
        if( opcode == SS_OP_PUSH_CONSTANT_STRING )
        {
            rsprot_pjstr(
                &buf, script->string_operands[i] ? script->string_operands[i] : "");
        }
        else if( ss_is_large_operand(opcode) )
        {
            rsprot_p4_1234(&buf, script->int_operands[i]);
        }
        else
        {
            rsprot_p1(&buf, script->int_operands[i]);
        }
    }

    /* ---- trailer --------------------------------------------------- */

    rsprot_p4_1234(&buf, script->op_count);
    rsprot_p2_12(&buf, script->int_local_count);
    rsprot_p2_12(&buf, script->string_local_count);
    rsprot_p2_12(&buf, script->int_arg_count);
    rsprot_p2_12(&buf, script->string_arg_count);

    rsprot_p1(&buf, script->switch_table_count);
    for( i = 0; i < script->switch_table_count; i++ )
    {
        const struct SSVM_SwitchTable* table = &script->switch_tables[i];
        int c;

        rsprot_p2_12(&buf, table->case_count);
        for( c = 0; c < table->case_count; c++ )
        {
            rsprot_p4_1234(&buf, table->cases[c].key);
            rsprot_p4_1234(&buf, table->cases[c].delta);
        }
    }

    /* The decoder finds the trailer by working back from this value, so the
     * "+ 1" is load-bearing: it is what makes trailer_pos land on the
     * instruction count rather than one byte past it. */
    rsprot_p2_12(&buf, (int32_t)(switch_bytes + 1));

    if( !rsprot_buf_ok(&buf) )
        return SSVM_ErrorSet(err, script->id, (long)buf.wpos, "encode overflowed");

    if( (size_t)buf.wpos != needed )
        return SSVM_ErrorSet(
            err, script->id, (long)buf.wpos, "encode wrote %zu bytes, sizing said %zu",
            (size_t)buf.wpos, needed);

    if( out_length )
        *out_length = (size_t)buf.wpos;
    return 1;
}

/* ------------------------------------------------------------------ */

static void
free_local_names(
    struct ToriMem_Group* group,
    struct SSVM_Script* script)
{
    int count = script->int_local_count + script->string_local_count;

    if( !script->local_names )
        return;
    for( int i = 0; i < count; i++ )
        ToriMem_Free(group, script->local_names[i]);
    ToriMem_Free(group, script->local_names);
    script->local_names = NULL;
}

/* Append `c` at `*length`, within `capacity` (one byte kept for the NUL). */
static void
names_put(
    char* out,
    size_t capacity,
    size_t* length,
    char c)
{
    if( out && *length + 1 < capacity )
        out[*length] = c;
    (*length)++;
}

size_t
SSVM_ScriptLocalNamesFormat(
    const struct SSVM_Script* script,
    char* out,
    size_t capacity)
{
    int count;
    size_t length = 0;

    assert(script);
    count = script->int_local_count + script->string_local_count;
    if( out && capacity )
        out[0] = '\0';
    if( !script->local_names || count == 0 )
        return 0;
    for( int i = 0; i < count; i++ )
    {
        const char* name = script->local_names[i] ? script->local_names[i] : "";

        if( i == script->int_local_count )
            names_put(out, capacity, &length, '\t');
        else if( i > 0 )
            names_put(out, capacity, &length, ',');
        for( ; *name; name++ )
            names_put(out, capacity, &length, *name);
    }
    if( script->string_local_count == 0 )
        names_put(out, capacity, &length, '\t');
    if( out && capacity )
        out[length < capacity ? length : capacity - 1] = '\0';
    return length;
}

/* Split `text[0..length)` on ',' into exactly `count` names at `names`;
 * an empty text is zero names. 1 when the count matched. */
static int
names_split(
    struct ToriMem_Group* group,
    const char* text,
    size_t length,
    int count,
    char** names)
{
    int index = 0;
    size_t start = 0;

    if( length == 0 )
        return count == 0;
    for( size_t i = 0; i <= length; i++ )
    {
        if( i < length && text[i] != ',' )
            continue;
        if( index >= count )
            return 0;
        if( i > start )
        {
            names[index] = (char*)ToriMem_Alloc(group, i - start + 1);
            assert(names[index]);
            memcpy(names[index], text + start, i - start);
            names[index][i - start] = '\0';
        }
        index++;
        start = i + 1;
    }
    return index == count;
}

int
SSVM_ScriptLocalNamesParse(
    struct ToriMem_Group* group,
    struct SSVM_Script* script,
    const char* text,
    size_t length)
{
    int count;
    const char* tab;
    char** names;

    assert(group);
    assert(script);
    assert(text);
    free_local_names(group, script);
    count = script->int_local_count + script->string_local_count;
    tab = memchr(text, '\t', length);
    if( !tab || memchr(tab + 1, '\t', length - (size_t)(tab + 1 - text)) )
        return 0;
    if( count == 0 )
        return length == 1;
    names = (char**)ToriMem_Calloc(group, (size_t)count, sizeof(char*));
    assert(names);
    if( names_split(group, text, (size_t)(tab - text), script->int_local_count, names) &&
        names_split(group, tab + 1, length - (size_t)(tab + 1 - text), script->string_local_count,
                    names + script->int_local_count) )
    {
        script->local_names = names;
        return 1;
    }
    for( int i = 0; i < count; i++ )
        ToriMem_Free(group, names[i]);
    ToriMem_Free(group, names);
    return 0;
}

const char*
SSVM_ScriptLocalName(
    const struct SSVM_Script* script,
    int is_string,
    int slot)
{
    assert(script);
    if( !script->local_names || slot < 0 )
        return NULL;
    if( is_string )
    {
        if( slot >= script->string_local_count )
            return NULL;
        return script->local_names[script->int_local_count + slot];
    }
    if( slot >= script->int_local_count )
        return NULL;
    return script->local_names[slot];
}

void
SSVM_ScriptFreeIn(
    struct ToriMem_Group* group,
    struct SSVM_Script* script)
{
    int i;

    assert(group);
    if( !script )
        return;

    ToriMem_Free(group, script->name);
    ToriMem_Free(group, script->source_path);

    if( script->string_operands )
    {
        for( i = 0; i < script->op_count; i++ )
            ToriMem_Free(group, script->string_operands[i]);
    }
    ToriMem_Free(group, script->string_operands);
    ToriMem_Free(group, script->opcodes);
    ToriMem_Free(group, script->int_operands);

    if( script->switch_tables )
    {
        for( i = 0; i < script->switch_table_count; i++ )
            ToriMem_Free(group, script->switch_tables[i].cases);
    }
    ToriMem_Free(group, script->switch_tables);

    ToriMem_Free(group, script->line_pcs);
    ToriMem_Free(group, script->line_numbers);
    free_local_names(group, script);

    memset(script, 0, sizeof(*script));
    script->lookup_key = -1;
}

void
SSVM_ScriptFree(struct SSVM_Script* script)
{
    SSVM_ScriptFreeIn(ToriMem_ServerScripts(), script);
}

int32_t
SSVM_ScriptLineNumber(
    const struct SSVM_Script* script,
    int32_t pc)
{
    int i;

    assert(script);
    if( !script->line_count )
        return 0;

    for( i = 0; i < script->line_count; i++ )
    {
        if( script->line_pcs[i] > pc )
        {
            /* The reference returns lines[i - 1] here, which reads lines[-1]
             * when the first entry already exceeds pc — undefined in JS, out of
             * bounds in C. pc == -1 before the first op makes that reachable. */
            return script->line_numbers[i > 0 ? i - 1 : 0];
        }
    }
    return script->line_numbers[script->line_count - 1];
}

const char*
SSVM_ScriptFileName(const struct SSVM_Script* script)
{
    const char* slash;

    assert(script);
    if( !script->source_path )
        return "";

    slash = strrchr(script->source_path, '/');
    if( slash )
        return slash + 1;
    return script->source_path;
}

int
SSVM_ScriptTrigger(const struct SSVM_Script* script)
{
    assert(script);
    if( script->lookup_key < 0 )
        return -1;
    return script->lookup_key & 0xff;
}

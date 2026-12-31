#include "clientscript.h"
#include "../rscache_alloc.h"

#include "../rscache_rev.h"
#include "../rsbuffer.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t
RSCache_ClientScriptEncodeBound(const struct RSCache_ClientScript* script)
{
    assert(script);

    const struct RSCache_CS2_Script* cs2 = &script->script;
    uint32_t total = (uint32_t)(cs2->signature ? strlen(cs2->signature) : 0) + 1u;
    /* Worst case per op: u16 opcode plus an 8-byte long operand. Strings are counted
     * separately since they can exceed that. */
    total += (uint32_t)cs2->op_count * 10u;
    for( int i = 0; i < cs2->op_count; i++ )
    {
        if( cs2->string_operands && cs2->string_operands[i] )
            total += (uint32_t)strlen(cs2->string_operands[i]) + 1u;
    }
    total += (uint32_t)CLIENTSCRIPT_FOOTER_V2;
    total += (uint32_t)clientscript_switch_bytes(cs2);
    total += 64u;
    return total;
}

uint32_t
RSCache_ClientScriptEncodeForm(
    const struct RSCache_ClientScript* script,
    const struct RSCache_ClientScriptForm* form,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(script);
    assert(form);
    assert(out);

    const struct RSCache_CS2_Script* cs2 = &script->script;
    if( cs2->op_count <= 0 || !cs2->opcodes || !cs2->int_operands )
        return 0;
    if( out_capacity < RSCache_ClientScriptEncodeBound(script) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    if( !form->put(form, cs2, &buffer) )
        return 0;
    return buffer.position;
}

uint32_t
RSCache_ClientScriptEncode(
    const struct RSCache* cache,
    const struct RSCache_ClientScript* script,
    uint8_t* out,
    uint32_t out_capacity)
{
    return RSCache_ClientScriptEncodeForm(
        script, RSCache_ClientScriptProfileForm(cache), out, out_capacity);
}

const struct RSCache_ClientScriptForm*
RSCache_ClientScriptProfileForm(const struct RSCache* cache)
{
    const struct RSCache_ClientScriptForm* form = RSCache_ProfileRev(cache)->misc.clientscript;
    assert(form);
    return form;
}

struct RSCache_ClientScript*
RSCache_ClientScriptNewFromDecodeForm(
    int script_id,
    const uint8_t* data,
    int data_size,
    const struct RSCache_ClientScriptForm* form,
    bool quiet)
{
    assert(data);
    assert(data_size > 0);
    assert(form);

    struct RSCache_ClientScript* decoded = form->get(form, script_id, data, data_size);
    if( decoded )
        return decoded;

    if( quiet )
        return NULL;

    fprintf(
        stderr,
        "RSCache_ClientScriptNewFromDecodeForm: script %d decode failed (trailer=%s)\n",
        script_id,
        form->trailer_name);
    return NULL;
}

struct RSCache_ClientScript*
RSCache_ClientScriptNewFromArchive(
    struct RSCache_Dat2DiskArchive* archive,
    int script_id,
    const struct RSCache_ClientScriptForm* form,
    bool quiet)
{
    assert(archive);
    assert(script_id >= 0);

    struct RSCache_ClientScript* script = RSCache_ClientScriptNewFromDecodeForm(
        script_id, (const uint8_t*)archive->data, archive->data_size, form, quiet);
    return script;
}

void
RSCache_ClientScriptFreeInplace(struct RSCache_ClientScript* script)
{
    if( !script )
        return;
    RSCache_CS2_ScriptFree(&script->script);
}

void
RSCache_ClientScriptFree(struct RSCache_ClientScript* script)
{
    if( !script )
        return;
    RSCache_ClientScriptFreeInplace(script);
    RSCACHE_FREE(script);
}

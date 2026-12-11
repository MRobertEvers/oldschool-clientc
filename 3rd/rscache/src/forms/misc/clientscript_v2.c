/*
 * clientscript_v2: OldSchool 237 on -- the trailer gains the local long and
 * long argument counts. See clientscript_forms.h.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "clientscript_forms.h"

#include "../../datatypes/cs2_script.h"
#include "../../rsbuffer.h"

static void
clientscript_v2_counts_get(
    struct RSCache_Buffer* trailer,
    struct RSCache_ClientScriptCounts* out)
{
    out->op_count = RSCache_BufferG4_1234(trailer);
    out->local_int_count = (int)RSCache_BufferG2_12(trailer);
    out->local_string_count = (int)RSCache_BufferG2_12(trailer);
    out->local_long_count = (int)RSCache_BufferG2_12(trailer);
    out->int_argument_count = (int)RSCache_BufferG2_12(trailer);
    out->string_argument_count = (int)RSCache_BufferG2_12(trailer);
    out->long_argument_count = (int)RSCache_BufferG2_12(trailer);
    out->switch_table_count = (int)RSCache_BufferG1(trailer);
}

static void
clientscript_v2_counts_put(
    struct RSCache_Buffer* buffer,
    const struct RSCache_CS2_Script* script)
{
    p4_1234(buffer, script->op_count);
    p2_12(buffer, script->local_int_count);
    p2_12(buffer, script->local_string_count);
    p2_12(buffer, script->local_long_count);
    p2_12(buffer, script->int_argument_count);
    p2_12(buffer, script->string_argument_count);
    p2_12(buffer, script->long_argument_count);
    p1(buffer, script->switch_table_count);
}

const struct RSCache_ClientScriptForm clientscript_v2 = {
    .name = "clientscript_v2",
    .trailer_name = "modern",
    .footer_size = CLIENTSCRIPT_FOOTER_V2,
    .counts_get = clientscript_v2_counts_get,
    .counts_put = clientscript_v2_counts_put,
    .get = clientscript_get,
    .put = clientscript_put,
};

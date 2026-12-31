#ifndef RSCACHE_FORMS_MISC_CLIENTSCRIPT_FORMS_H
#define RSCACHE_FORMS_MISC_CLIENTSCRIPT_FORMS_H

/*
 * Clientscripts (`struct RSCache_ClientScript`, src/datatypes/clientscript.h).
 * The body (signature, then per op a u16 opcode and its operand) is one layout
 * for every revision; the trailer's fixed counts are not:
 *
 *   form              trailer counts after u32 op_count
 *   clientscript_v1   local int, local string, int arg, string arg
 *                     (12 bytes + switch count; footer 14)
 *   clientscript_v2   local int, local string, local long, int arg,
 *                     string arg, long arg (16 + switch count; footer 18):
 *                     OldSchool 237 added the long stack
 *   clientscript_launch_v1
 *                     the OldSchool launch build (revision 1): the same four
 *                     counts as v1, but the trailer is the last 12 bytes --
 *                     no switch tables, no switch count, no trailing length
 *                     -- and the body has its own operand rule (opcode 3 a
 *                     string; >= 100 and 21/38/39 an unsigned byte; every
 *                     other opcode a u32, 61/62/63 included)
 *
 * The footer size is how far before the trailing u16 length the trailer
 * starts when it has no switch tables; the decoder locates the trailer with
 * it, so a script decoded with the wrong form is refused, not misread.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include <stdbool.h>
#include <stdint.h>

struct RSCache_Buffer;
struct RSCache_CS2_Script;
struct RSCache_ClientScript;

/** The trailer's fixed fields, as read. */
struct RSCache_ClientScriptCounts
{
    int op_count;
    int local_int_count;
    int local_string_count;
    int local_long_count;
    int int_argument_count;
    int string_argument_count;
    int long_argument_count;
    int switch_table_count;
};

/** How an instruction's operand is stored in a v1 or v2 body. */
enum RSCache_ClientScriptOperand
{
    RSCACHE_CLIENTSCRIPT_OPERAND_NONE = 0,
    RSCACHE_CLIENTSCRIPT_OPERAND_INT8,
    RSCACHE_CLIENTSCRIPT_OPERAND_INT32,
    RSCACHE_CLIENTSCRIPT_OPERAND_INT64,
    RSCACHE_CLIENTSCRIPT_OPERAND_STRING,
    RSCACHE_CLIENTSCRIPT_OPERAND_COUNT,
};

/** The operand of wire id `opcode`: the one rule every reader and writer of a
 *  v1 or v2 body goes by. (The launch container has its own.) */
enum RSCache_ClientScriptOperand
RSCache_ClientScriptOperandOf(int opcode);

struct RSCache_ClientScriptForm
{
    const char* name;
    /** "legacy" / "modern": the word the decode-failure line uses. */
    const char* trailer_name;
    /** Bytes from the trailer's start to the end of the file, switch
     *  tables and their count byte excluded. */
    int footer_size;
    /** The fixed fields, op_count through the switch count. */
    void (*counts_get)(
        struct RSCache_Buffer* trailer,
        struct RSCache_ClientScriptCounts* out);
    /** The inverse, from `script`. */
    void (*counts_put)(
        struct RSCache_Buffer* buffer,
        const struct RSCache_CS2_Script* script);
    /** The whole container: a new script, or NULL when `data` is not in this
     *  layout. v1 and v2 share clientscript_get (body, then the counts and
     *  switch tables placed by the trailing length); the launch container
     *  has its own. */
    struct RSCache_ClientScript* (*get)(
        const struct RSCache_ClientScriptForm* form,
        int script_id,
        const uint8_t* data,
        int data_size);
    /** The inverse, into `buffer` (sized by RSCache_ClientScriptEncodeBound).
     *  False, with nothing promised about `buffer`, for a script this layout
     *  cannot carry. */
    bool (*put)(
        const struct RSCache_ClientScriptForm* form,
        const struct RSCache_CS2_Script* script,
        struct RSCache_Buffer* buffer);
};

extern const struct RSCache_ClientScriptForm clientscript_v1;
extern const struct RSCache_ClientScriptForm clientscript_v2;
extern const struct RSCache_ClientScriptForm clientscript_launch_v1;

#endif

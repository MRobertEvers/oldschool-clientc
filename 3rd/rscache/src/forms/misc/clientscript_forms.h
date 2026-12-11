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
 *
 * The footer size is how far before the trailing u16 length the trailer
 * starts when it has no switch tables; the decoder locates the trailer with
 * it, so a script decoded with the wrong form is refused, not misread.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

struct RSCache_Buffer;
struct RSCache_CS2_Script;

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
};

extern const struct RSCache_ClientScriptForm clientscript_v1;
extern const struct RSCache_ClientScriptForm clientscript_v2;

#endif

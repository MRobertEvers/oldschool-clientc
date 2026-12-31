#ifndef RSCACHE_DATATYPES_CLIENTSCRIPT_H
#define RSCACHE_DATATYPES_CLIENTSCRIPT_H

#include "../dat2disk.h"
#include "../rscache_profile.h"
#include "cs2_script.h"
#include "../forms/misc/clientscript_forms.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * A clientscript's container is one of three layouts, its forms
 * (src/forms/misc/clientscript_forms.h): `clientscript_v1` without the long
 * stack counts, `clientscript_v2` with them (OldSchool 237 on), and
 * `clientscript_launch_v1`, the OldSchool launch build's (revision 1: a fixed
 * 12-byte trailer, no switch tables, its own operand widths). A caller that
 * knows the cache asks RSCache_ClientScriptProfileForm; one that does not
 * tries them in turn, all but the last quietly -- each decoder validates the
 * whole container, so a wrong guess is refused rather than misparsed.
 */

/** The trailer form this cache's revision table names. Asserts a profile
 *  with no table (RSCache_ProfileRev). */
const struct RSCache_ClientScriptForm*
RSCache_ClientScriptProfileForm(const struct RSCache* cache);

struct RSCache_ClientScript
{
    struct RSCache_CS2_Script script;
};

/**
 * Decode one script with `form`'s trailer. NULL if the data does not fit that
 * layout. `quiet` suppresses the "decode failed" line: for the first of a
 * try-both pair, whose refusal is the normal path; the second stays loud.
 */
struct RSCache_ClientScript*
RSCache_ClientScriptNewFromDecodeForm(
    int script_id,
    const uint8_t* data,
    int data_size,
    const struct RSCache_ClientScriptForm* form,
    bool quiet);

/**
 * Encode a clientscript.
 *
 * Layout, for reference:
 *
 *   [0]            NUL-terminated signature
 *   [after sig]    body: per op a u16 opcode then an operand whose width the opcode
 *                  selects
 *   [trailer_pos]  u32 op_count, u16 local_int, u16 local_string,
 *                  [modern: u16 local_long], u16 int_arg, u16 string_arg,
 *                  [modern: u16 long_arg], u8 switch_count,
 *                  then per switch: u16 case_count, per case u32 key + u32 target
 *   [end]          u16 trailer_len
 *
 * The decoder finds the trailer with
 * `trailer_pos = data_size - footer_size - trailer_len`, which only works if
 * **`trailer_len` is the switch-table byte count plus one** — the +1 covering the
 * switch-count byte that `footer_size` does not. Measured across every script in
 * cache.osrs230, with and without switch tables: S=0 gives 1, S=50 gives 51, S=92
 * gives 93, S=162 gives 163, S=192 gives 193, S=418 gives 419.
 *
 * `PUSH_CONSTANT_LONG` (LCONST) is stored in `long_operands` as a full int64.
 *
 * The launch container (clientscript_launch_v1) is the signature, the body by
 * its own operand rule and then the four u16 counts after the u32 op count,
 * nothing more; it refuses switch tables and the long stack.
 *
 * Returns bytes written, or 0 on failure (including a script the form
 * cannot carry).
 */
uint32_t
RSCache_ClientScriptEncode(
    const struct RSCache* cache,
    const struct RSCache_ClientScript* script,
    uint8_t* out,
    uint32_t out_capacity);

/** As RSCache_ClientScriptEncode, with the trailer form named. */
uint32_t
RSCache_ClientScriptEncodeForm(
    const struct RSCache_ClientScript* script,
    const struct RSCache_ClientScriptForm* form,
    uint8_t* out,
    uint32_t out_capacity);

/** Worst-case output size for RSCache_ClientScriptEncode. */
uint32_t
RSCache_ClientScriptEncodeBound(const struct RSCache_ClientScript* script);

struct RSCache_ClientScript*
RSCache_ClientScriptNewFromArchive(
    struct RSCache_Dat2DiskArchive* archive,
    int script_id,
    const struct RSCache_ClientScriptForm* form,
    bool quiet);

void
RSCache_ClientScriptFree(struct RSCache_ClientScript* script);

/**
 * Release what a script owns, without freeing the script.
 *
 * For one the caller did not allocate — `RSCache_CS2_Compile` fills a struct the
 * caller supplies, and that struct is usually on the stack. Passing it to
 * RSCache_ClientScriptFree frees a pointer malloc never returned.
 */
void
RSCache_ClientScriptFreeInplace(struct RSCache_ClientScript* script);

#endif

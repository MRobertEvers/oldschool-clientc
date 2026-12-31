#ifndef CS2_SCRIPT_DECODE_H
#define CS2_SCRIPT_DECODE_H

#include "cs2vm2/cs2vm2_script.h"

#include <stdint.h>

/*
 * A client script's cache bytes to the script the VM runs, in one step.
 *
 * The bytes are walked twice: once to check the whole container and count what
 * it holds, once to write it. The result is an ordinary CS2VM2_Script whose
 * arrays, constants and switch tables all lie in one allocation
 * (CS2VM2_Script::block), translated by the decoder's dialect and prepared
 * (CS2VM2_ScriptPrepare), with no jit overlay yet.
 *
 * It reads the two layouts every cache since dat2 uses, clientscript_v1 and
 * clientscript_v2 (3rd/rscache/src/forms/misc/clientscript_forms.h), v1 first.
 * v1 goes first because a v1 script read as v2 can come out as a different,
 * plausible instruction stream, while either layout refuses bytes it does not
 * consume exactly.
 *
 * The decoder owns its dialect's wire table and nothing else; it keeps no
 * script. One per cache, freed by whoever made it.
 */
struct CS2ScriptDecoder;

struct CS2ScriptDecoder*
CS2ScriptDecoder_New(struct CS2VM2_Dialect const* dialect);

void
CS2ScriptDecoder_Free(struct CS2ScriptDecoder* decoder);

/*
 * The script, allocated from ToriMem_Script() (CS2VM2_ScriptFree, then free the
 * struct), or NULL when `data` is in neither layout. NULL is an answer, not an
 * error: the launch build's container is a third layout, and its caller goes on
 * to try it (task_dat2_clientscript_load.c).
 */
struct CS2VM2_Script*
CS2ScriptDecoder_Decode(
    struct CS2ScriptDecoder const* decoder,
    int script_id,
    uint8_t const* data,
    int data_size);

#endif

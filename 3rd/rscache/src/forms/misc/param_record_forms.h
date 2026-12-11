#ifndef RSCACHE_FORMS_MISC_PARAM_RECORD_FORMS_H
#define RSCACHE_FORMS_MISC_PARAM_RECORD_FORMS_H

/*
 * dat2 struct and inv records (`struct RSCache_Dat2ConfigStruct`, config group
 * 34; `struct RSCache_Dat2ConfigInv`, group 5): the records whose content is
 * mostly a param map, as opcode-stream forms (src/forms/parts/opstream.h).
 *
 *   form                  what
 *   struct_osrs_v1        249 params, 3-byte keys (every Jagex revision)
 *   struct_osrs_param_v1  249 params, 4-byte keys (`param` in the wide set;
 *                         the server's bodies)
 *   inv_osrs_v1           2 size, 249 params, 3-byte keys
 *   inv_osrs_param_v1     2 size, 249 params, 4-byte keys
 *
 * The profile entry points (RSCache_Dat2Config{Struct,Inv}{Decode,Encode}Profile)
 * read the revision's `misc.struct_config` / `misc.inv` slot; the older entry
 * points without a profile keep 3-byte keys.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "../parts/opstream.h"
#include "../../rsbuffer.h"

#include "../../datatypes/dat2_config_inv.h"
#include "../../datatypes/dat2_config_struct.h"

extern const struct RSCache_OpForm struct_osrs_v1;
extern const struct RSCache_OpForm struct_osrs_param_v1;
extern const struct RSCache_OpForm inv_osrs_v1;
extern const struct RSCache_OpForm inv_osrs_param_v1;

/** The param key width `form` (one of the four above) writes. */
enum RSCache_ParamKey
RSCache_ParamRecordFormKey(const struct RSCache_OpForm* form);

#endif

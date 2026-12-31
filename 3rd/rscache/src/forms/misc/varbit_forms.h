#ifndef RSCACHE_FORMS_MISC_VARBIT_FORMS_H
#define RSCACHE_FORMS_MISC_VARBIT_FORMS_H

/*
 * dat2 varbit records (`struct RSCache_Dat2ConfigVarbit`, config group 14) as
 * opcode-stream forms (src/forms/parts/opstream.h).
 *
 *   form                 what
 *   varbit_osrs_v1       1 basevar (u16), startbit, endbit; 10 debugname
 *   varbit_osrs_wide_v1  1 with a four-byte basevar (the osrs243 wide set:
 *                        docs/PACK_REVCONFIG.md, "Wide ids on the client")
 *
 * The profile entry points (RSCache_Dat2ConfigVarbit{Decode,Encode}Profile)
 * read the revision's `misc.varbit` slot; the older entry points without a
 * profile keep the two-byte basevar.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "../parts/opstream.h"
#include "../../rsbuffer.h"

#include "../../datatypes/dat2_entity_ops.h"
#include "../../datatypes/dat2_config_var.h"

extern const struct RSCache_OpForm varbit_osrs_v1;
extern const struct RSCache_OpForm varbit_osrs_wide_v1;

/** The basevar width `form` (one of the two above) writes. */
enum RSCache_VarIdWidth
RSCache_VarbitFormVarWidth(const struct RSCache_OpForm* form);

#endif

#ifndef RSCACHE_FORMS_MISC_SPOTANIM_FORMS_H
#define RSCACHE_FORMS_MISC_SPOTANIM_FORMS_H

/*
 * dat2 spotanim records (`struct RSCache_Dat2ConfigSpotanim`, config group 13),
 * opcode-stream forms for src/forms/parts/opstream.h.
 *
 *   form               decodes                              a record built by
 *                                                           hand (model_opcode
 *                                                           0) writes its model
 *   spotanim_osrs_v1   OldSchool: 1/2 u16, 3 i32 model,     with opcode 1 when
 *                      9 name, 10 flag                      it fits a u16
 *   spotanim_osrs_v2   the same                             with opcode 3:
 *                                                           OldSchool 237 on
 *   spotanim_rs2_v1    RS2 727: 1/2 BigSmart, 9 and 11..16  with opcode 1 (a
 *                      terrain conformance                  BigSmart); refuses
 *                                                           a name
 *
 * A decoded record re-encodes in the opcode its model came in. Unknown codes
 * print "Unrecognized dat2 spotanim opcode" and stop the record with
 * `_consumed` 0.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "../parts/opstream.h"

#include "../../datatypes/dat2_config_spotanim.h"

extern const struct RSCache_OpForm spotanim_osrs_v1;
extern const struct RSCache_OpForm spotanim_osrs_v2;
/* spotanim_osrs_v2 with a four-byte seq id (a wide set with `seq`). */
extern const struct RSCache_OpForm spotanim_osrs_wide_v1;
extern const struct RSCache_OpForm spotanim_rs2_v1;

#endif

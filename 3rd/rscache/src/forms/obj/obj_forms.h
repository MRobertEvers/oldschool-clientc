#ifndef RSCACHE_FORMS_OBJ_OBJ_FORMS_H
#define RSCACHE_FORMS_OBJ_OBJ_FORMS_H

/*
 * The obj area's canonical forms: opcode-stream tables for the driver in
 * src/forms/parts/opstream.h. One per byte layout; see each file's header.
 *
 *   form         record                        flags word (old codec id)
 *   obj_jag_v1   struct RSCache_Dat1ConfigObj    (dat1, no id)
 *   obj_osrs_v1  struct RSCache_Dat2ConfigObj    0 (OBJ_DEFAULT)
 *   obj_osrs_v2  struct RSCache_Dat2ConfigObj    REV237_ENTITY_OPS|REV237_INT_MODEL_IDS
 *   obj_osrs_v3  struct RSCache_Dat2ConfigObj    ... |REV238_UNTRADEABLE
 *   obj_osrs_v4  struct RSCache_Dat2ConfigObj    ... |REV239_STACKABLE2
 *   obj_osrs_v5  struct RSCache_Dat2ConfigObj    ... |REV241_OP251
 *   obj_rs2_v1   struct RSCache_Dat2ConfigObj    RS2_530 (OBJ_RS2_530)
 *   obj_rs2_v2   struct RSCache_Dat2ConfigObj    RS2_634 (OBJ_RS2_634)
 *   obj_rs2_v3   struct RSCache_Dat2ConfigObj    RS2_BUILD670 (OBJ_RS2_BUILD670)
 *
 * The codec ids in brackets were deleted with the revision ladders; the test
 * oracles (test/oracle_pins.h) still spell them.
 *
 * Every form encodes the layout it decodes. The RS2 forms had no puts -- no
 * RS2 obj encoder existed, and an RS2 profile wrote obj_osrs_v1 (EXCEPTIONS.md
 * B23, bug O3); their puts are the RS2 encoders now, and what their decoders
 * read without a typed field is kept in `raw_ops` and written back, so
 * decode -> encode -> decode is lossless. No RS2 cache is available to check
 * them byte for byte: test/test_obj_fixes.c proves the round trip only.
 *
 * OWNED BY THE OBJ AREA AGENT.
 */

#include "../parts/opstream.h"

#include "../../datatypes/dat1_config_obj.h"
#include "../../datatypes/dat2_config_obj.h"

extern const struct RSCache_OpForm obj_jag_v1;
extern const struct RSCache_OpForm obj_osrs_v1;
extern const struct RSCache_OpForm obj_osrs_v2;
extern const struct RSCache_OpForm obj_osrs_v3;
extern const struct RSCache_OpForm obj_osrs_v4;
extern const struct RSCache_OpForm obj_osrs_v5;
extern const struct RSCache_OpForm obj_osrs_wide_v2;
extern const struct RSCache_OpForm obj_osrs_wide_param_v2;
extern const struct RSCache_OpForm obj_osrs_param_v1;
extern const struct RSCache_OpForm obj_rs2_v1;
extern const struct RSCache_OpForm obj_rs2_v2;
extern const struct RSCache_OpForm obj_rs2_v3;

#endif

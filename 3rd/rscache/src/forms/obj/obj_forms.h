#ifndef RSCACHE_FORMS_OBJ_OBJ_FORMS_H
#define RSCACHE_FORMS_OBJ_OBJ_FORMS_H

/*
 * The obj area's canonical forms: opcode-stream tables for the driver in
 * src/forms/parts/opstream.h. One per byte layout; see each file's header.
 *
 *   form         record                        today's id (flags word / codec)
 *   obj_jag_v1   struct RSCache_Dat1ConfigObj    (dat1, no id)
 *   obj_osrs_v1  struct RSCache_Dat2ConfigObj    0                     / RSCACHE_CODEC_OBJ_DEFAULT
 *   obj_osrs_v2  struct RSCache_Dat2ConfigObj    REV237_ENTITY_OPS|REV237_INT_MODEL_IDS
 *   obj_osrs_v3  struct RSCache_Dat2ConfigObj    ... |REV238_UNTRADEABLE
 *   obj_osrs_v4  struct RSCache_Dat2ConfigObj    ... |REV239_STACKABLE2
 *   obj_osrs_v5  struct RSCache_Dat2ConfigObj    ... |REV241_OP251
 *   obj_rs2_v1   struct RSCache_Dat2ConfigObj    RS2_530 / RSCACHE_CODEC_OBJ_RS2_530      (decode-only)
 *   obj_rs2_v2   struct RSCache_Dat2ConfigObj    RS2_634 / RSCACHE_CODEC_OBJ_RS2_634      (decode-only)
 *   obj_rs2_v3   struct RSCache_Dat2ConfigObj    RS2_BUILD670 / RSCACHE_CODEC_OBJ_RS2_BUILD670 (decode-only)
 *
 * The RS2 forms have no puts: no RS2 obj encoder ever existed. What a profile
 * of those revisions WRITES is the OldSchool base layout, obj_osrs_v1 -- the
 * pre-forms encoder ignored the RS2 flag bits (EXCEPTIONS.md B23) -- and the
 * revision tables state that as a separate slot (obj_slots.h).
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
extern const struct RSCache_OpForm obj_rs2_v1;
extern const struct RSCache_OpForm obj_rs2_v2;
extern const struct RSCache_OpForm obj_rs2_v3;

#endif

#ifndef RSCACHE_FORMS_LOC_LOC_FORMS_H
#define RSCACHE_FORMS_LOC_LOC_FORMS_H

/*
 * The loc area's canonical forms: opcode-stream tables for the driver in
 * src/forms/parts/opstream.h, one per byte layout a revision can have. Every
 * form decodes `struct RSCache_Dat2ConfigLoc` (dat1 included).
 *
 *   form                 layout                             RSCACHE_CONFIG_LOC_DECODE_* word
 *   loc_jag_v1           dat1 (LostCity 225..289)           DAT
 *   loc_osrs_v1          OldSchool before 220               DAT2 (0)
 *   loc_osrs_kronos_v1   the Kronos build of OldSchool 184   KRONOS
 *   loc_osrs_v2          OldSchool 220..236                 OSRS_220
 *   loc_osrs_v3          OldSchool 237..241                 OSRS_220 | REV237_*
 *   loc_osrs_v4          OldSchool 242+                     OSRS_220 | REV237_* | REV242_MULTI24
 *   loc_rs2_v1           RS2 530 / 558 (flat model lists)   RS2 | RS2_530
 *   loc_rs2_v2           RS2 634 / 643 (nested models)      RS2 | RS2_NESTED_MODELS
 *   loc_rs2_v3           RS2 727 (nested, big-smart ids)    RS2 | RS2_NESTED_MODELS | LARGE_MODEL_IDS
 *
 * The flag words are what RSCache_Dat2ConfigLocFlags answered for those
 * profiles before the forms migration; dat2_config_loc.c keeps the
 * word <-> form table for the callers that still speak flags. No form reads a
 * flag.
 *
 * OWNED BY THE LOC AREA AGENT.
 */

#include "../parts/opstream.h"

#include "../../datatypes/dat2_config_loc.h"

extern const struct RSCache_OpForm loc_jag_v1;
extern const struct RSCache_OpForm loc_osrs_v1;
extern const struct RSCache_OpForm loc_osrs_kronos_v1;
extern const struct RSCache_OpForm loc_osrs_v2;
extern const struct RSCache_OpForm loc_osrs_v3;
extern const struct RSCache_OpForm loc_osrs_v4;
extern const struct RSCache_OpForm loc_osrs_wide_v1;
extern const struct RSCache_OpForm loc_osrs_wide_param_v1;
extern const struct RSCache_OpForm loc_osrs_param_v1;
extern const struct RSCache_OpForm loc_rs2_v1;
extern const struct RSCache_OpForm loc_rs2_v2;
extern const struct RSCache_OpForm loc_rs2_v3;

#endif

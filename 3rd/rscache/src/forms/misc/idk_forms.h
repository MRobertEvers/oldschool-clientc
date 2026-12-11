#ifndef RSCACHE_FORMS_MISC_IDK_FORMS_H
#define RSCACHE_FORMS_MISC_IDK_FORMS_H

/*
 * dat2 identkit records (`struct RSCache_Dat2ConfigIdk`), opcode-stream forms
 * for src/forms/parts/opstream.h.
 *
 *   form          writes model ids as                      old encode flag
 *   idk_osrs_v1   u16 (2 / 60+i) unless a value needs i32   0
 *   idk_osrs_v2   i32 (5 / 70+i) always; OldSchool 237 on   RSCACHE_CONFIG_IDK_ENCODE_INT_MODEL_IDS
 *
 * They DECODE identically: every dat2 identkit stream may carry either width,
 * so the decode entry points (which take no profile) use idk_osrs_v1.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "../parts/opstream.h"

#include "../../datatypes/dat2_config_idk.h"

extern const struct RSCache_OpForm idk_osrs_v1;
extern const struct RSCache_OpForm idk_osrs_v2;

#endif

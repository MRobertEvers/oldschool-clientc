#ifndef RSCACHE_FORMS_MISC_HITSPLAT_FORMS_H
#define RSCACHE_FORMS_MISC_HITSPLAT_FORMS_H

/*
 * dat2 hitsplat records (`struct RSCache_Dat2ConfigHitsplat`, config group 32),
 * opcode-stream forms for src/forms/parts/opstream.h.
 *
 *   form                 what                                 old flag word
 *   hitsplat_osrs_v1     the OldSchool opcode set             RSCACHE_CONFIG_HITSPLAT_DECODE_OSRS
 *   hitsplat_absent_v1   no opcode at all: group 32 of this   0
 *                        revision is not a hitsplat stream
 *                        (RS2's is BAS; dat1 has none)
 *
 * hitsplat_absent_v1 is what every non-OldSchool revision decoded group 32
 * with: the defaults, the first code read and refused. It lists no rows (so
 * RSCache_OpFormVerify, which wants at least one, is not asked of it) and
 * writes nothing but a terminator.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "../parts/opstream.h"

#include "../../datatypes/dat2_config_hitsplat.h"

extern const struct RSCache_OpForm hitsplat_osrs_v1;
extern const struct RSCache_OpForm hitsplat_absent_v1;

#endif

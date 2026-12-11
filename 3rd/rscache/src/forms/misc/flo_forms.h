#ifndef RSCACHE_FORMS_MISC_FLO_FORMS_H
#define RSCACHE_FORMS_MISC_FLO_FORMS_H

/*
 * Floor types: underlay (`struct RSCache_Dat2ConfigUnderlay`) and overlay
 * (`struct RSCache_Dat2ConfigOverlay`) records, opcode-stream forms for
 * src/forms/parts/opstream.h. Underlay and overlay always move together.
 *
 *   form               what                                    named by
 *   underlay_osrs_v1   1 = colour; any other code is skipped    OldSchool, dat1
 *                      as payload-free
 *   underlay_rs2_v1    1 colour, 2 u16 texture, 3 scale, 4/5    RS2 dat2
 *                      flags; anything else stops
 *   overlay_osrs_v1    1, 2 u8 texture, 3 flag, 5, 6 name, 7    OldSchool, dat1
 *   overlay_rs2_v1     1, 2, 5, 7 as above; 3 is a u16 texture  RS2 dat2
 *                      (65535 = none); 8-16 the RS2 set
 *
 * Each revision table names its pair in `misc.underlay` / `misc.overlay`
 * (src/revisions/slots/slots_misc.h). RS2 is every RS2 dat2 revision (void's
 * Underlay/OverlayDecoder.kt); OldSchool and dat1 take the osrs forms. The encoders write the OldSchool shape only:
 * the rs2 forms put the codes they share with it and leave the RS2-only codes
 * decode-only, and no table names an rs2 form for writing
 * (misc.overlay_encode is NULL there).
 *
 * OWNED BY THE MISC AREA AGENT.
 */

#include "../parts/opstream.h"

#include "../../datatypes/dat2_config_flo.h"

extern const struct RSCache_OpForm underlay_osrs_v1;
extern const struct RSCache_OpForm underlay_rs2_v1;
extern const struct RSCache_OpForm overlay_osrs_v1;
extern const struct RSCache_OpForm overlay_rs2_v1;

#endif

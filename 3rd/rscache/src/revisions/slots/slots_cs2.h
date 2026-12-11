#ifndef RSCACHE_REVISIONS_SLOTS_CS2_H
#define RSCACHE_REVISIONS_SLOTS_CS2_H

/*
 * Per-revision initialisers for `struct RSCache_Cs2Slots`
 * (src/forms/cs2/cs2_slots.h), one macro per revision table in
 * src/revisions/tables/. Data only (make check-forms).
 *
 * OldSchool 241 moved the Grand Exchange values to the long stack and 243
 * gave mobile_keyboardshowstring a third int. The RS2 and dat1 tables name
 * the latest form: that is what they were given before the slot existed (a
 * ladder on OldSchool revisions whose answer for any other lineage was its
 * default, the tree's era), and no RS2 or dat1 cache is compiled against
 * these signatures. Pinned per profile by test/test_cs2_command.c.
 */

#include "../../forms/cs2/cs2_slots.h"

#define RSCACHE_CS2_SLOTS_V1 { .commands = &cs2_commands_v1 }
#define RSCACHE_CS2_SLOTS_V2 { .commands = &cs2_commands_v2 }
#define RSCACHE_CS2_SLOTS_V3 { .commands = &cs2_commands_v3 }

#define RSCACHE_CS2_SLOTS_LC225 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_LC245_2 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_LC254 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_LC289 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_OSRS1 { .commands = &cs2_commands_launch_v1 }
#define RSCACHE_CS2_SLOTS_OSRS184 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS184_KRONOS RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS230 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS231 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS232 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS233 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS234 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS235 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS236 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS237 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS238 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS239 RSCACHE_CS2_SLOTS_V1
#define RSCACHE_CS2_SLOTS_OSRS241 RSCACHE_CS2_SLOTS_V2
#define RSCACHE_CS2_SLOTS_OSRS242 RSCACHE_CS2_SLOTS_V2
#define RSCACHE_CS2_SLOTS_OSRS243 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_RS377 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_RS530 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_RS558 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_RS634 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_RS634_VOID RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_RS643 RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_RS643_VOID RSCACHE_CS2_SLOTS_V3
#define RSCACHE_CS2_SLOTS_RS727 RSCACHE_CS2_SLOTS_V3

#endif

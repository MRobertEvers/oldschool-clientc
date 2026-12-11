#ifndef RSCACHE_REVISIONS_SLOTS_MODEL_H
#define RSCACHE_REVISIONS_SLOTS_MODEL_H

/*
 * Per-revision initialisers for `struct RSCache_ModelSlots`
 * (src/forms/model/model_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.model` member.
 *
 * OWNED BY THE MODEL AREA AGENT. Data only: no `if`, `switch`, `for`, `while`
 * or `?:` (make check-forms).
 *
 * Every revision names a model set (src/forms/model/model_sets.c says what
 * each holds and why): dat1 decodes every file as OB2 and authors OB2; RS2
 * dat2 sniffs the stamp and authors OB3; OSRS sniffs the stamp and authors
 * OB2 before 220 (kronos 184), ext_v2 from 230 (model_sets.c, M7).
 */

#include "../../forms/model/model_slots.h"

#define RSCACHE_MODEL_SLOTS_LC225 { .models = &RSCACHE_MODEL_SET_DAT1 }
#define RSCACHE_MODEL_SLOTS_LC245_2 { .models = &RSCACHE_MODEL_SET_DAT1 }
#define RSCACHE_MODEL_SLOTS_LC254 { .models = &RSCACHE_MODEL_SET_DAT1 }
#define RSCACHE_MODEL_SLOTS_LC289 { .models = &RSCACHE_MODEL_SET_DAT1 }
#define RSCACHE_MODEL_SLOTS_RS377 { .models = &RSCACHE_MODEL_SET_RS2_DAT1_SNIFF }
/* The launch build authors OB2 like every OldSchool revision before 220. */
#define RSCACHE_MODEL_SLOTS_OSRS1 { .models = &RSCACHE_MODEL_SET_OSRS_OB2 }
#define RSCACHE_MODEL_SLOTS_OSRS184_KRONOS { .models = &RSCACHE_MODEL_SET_OSRS_OB2 }
#define RSCACHE_MODEL_SLOTS_OSRS184 { .models = &RSCACHE_MODEL_SET_OSRS_OB2 }
#define RSCACHE_MODEL_SLOTS_OSRS230 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS231 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS232 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS233 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS234 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS235 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS236 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS237 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS238 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS239 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS241 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS242 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_OSRS243 { .models = &RSCACHE_MODEL_SET_OSRS_EXT_V2 }
#define RSCACHE_MODEL_SLOTS_RS530 { .models = &RSCACHE_MODEL_SET_RS2_DAT2 }
#define RSCACHE_MODEL_SLOTS_RS558 { .models = &RSCACHE_MODEL_SET_RS2_DAT2 }
#define RSCACHE_MODEL_SLOTS_RS634 { .models = &RSCACHE_MODEL_SET_RS2_DAT2 }
#define RSCACHE_MODEL_SLOTS_RS634_VOID { .models = &RSCACHE_MODEL_SET_RS2_DAT2 }
#define RSCACHE_MODEL_SLOTS_RS643 { .models = &RSCACHE_MODEL_SET_RS2_DAT2 }
#define RSCACHE_MODEL_SLOTS_RS643_VOID { .models = &RSCACHE_MODEL_SET_RS2_DAT2 }
#define RSCACHE_MODEL_SLOTS_RS727 { .models = &RSCACHE_MODEL_SET_RS2_DAT2 }

#endif

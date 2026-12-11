#ifndef RSCACHE_REVISIONS_SLOTS_MISC_H
#define RSCACHE_REVISIONS_SLOTS_MISC_H

/*
 * Per-revision initialisers for `struct RSCache_MiscSlots`
 * (src/forms/misc/misc_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.misc` member.
 *
 * OWNED BY THE MISC AREA AGENT. Replace a `{ 0 }` with the forms that revision
 * calls, as designated initialisers, e.g.
 *     #define RSCACHE_MISC_SLOTS_OSRS239 { .decode_x = x_v3_decode, ... }
 * Data only: no `if`, `switch`, `for`, `while` or `?:` (make check-forms).
 * `{ 0 }` means "not migrated yet": every member NULL.
 */

#include "../../forms/misc/misc_slots.h"

#define RSCACHE_MISC_SLOTS_LC225 { 0 }
#define RSCACHE_MISC_SLOTS_LC245_2 { 0 }
#define RSCACHE_MISC_SLOTS_LC254 { 0 }
#define RSCACHE_MISC_SLOTS_LC289 { 0 }
#define RSCACHE_MISC_SLOTS_RS377 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS184_KRONOS { 0 }
#define RSCACHE_MISC_SLOTS_OSRS184 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS230 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS231 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS232 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS233 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS234 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS235 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS236 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS237 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS238 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS239 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS241 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS242 { 0 }
#define RSCACHE_MISC_SLOTS_OSRS243 { 0 }
#define RSCACHE_MISC_SLOTS_RS530 { 0 }
#define RSCACHE_MISC_SLOTS_RS558 { 0 }
#define RSCACHE_MISC_SLOTS_RS634 { 0 }
#define RSCACHE_MISC_SLOTS_RS634_VOID { 0 }
#define RSCACHE_MISC_SLOTS_RS643 { 0 }
#define RSCACHE_MISC_SLOTS_RS643_VOID { 0 }
#define RSCACHE_MISC_SLOTS_RS727 { 0 }

#endif

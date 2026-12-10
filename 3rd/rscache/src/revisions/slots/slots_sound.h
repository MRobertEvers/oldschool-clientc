#ifndef RSCACHE_REVISIONS_SLOTS_SOUND_H
#define RSCACHE_REVISIONS_SLOTS_SOUND_H

/*
 * Per-revision initialisers for `struct RSCache_SoundSlots`
 * (src/forms/sound/sound_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.sound` member.
 *
 * OWNED BY THE SOUND AREA AGENT. Replace a `{ 0 }` with the forms that revision
 * calls, as designated initialisers, e.g.
 *     #define RSCACHE_SOUND_SLOTS_OSRS239 { .decode_x = x_v3_decode, ... }
 * Data only: no `if`, `switch`, `for`, `while` or `?:` (make check-forms).
 * `{ 0 }` means "not migrated yet": every member NULL.
 */

#include "../../forms/sound/sound_slots.h"

/* The three combinations the corpus has (sound_synth.h has the measurements):
 *   rs2/dat1 225..254  no filter, bank, Wave mixer
 *   rs2/dat1 289       filter,    bank, Wave mixer (the filter came first)
 *   every dat2         filter,    one archive per effect, rt4 mixer
 * rs2/dat1 377 would be synth_v2 + synth_bank_v1 + synth_mix_v2; it has no
 * table. */
#define RSCACHE_SOUND_SLOTS_DAT1_V1 { .synth = &RSCACHE_SYNTH_V1, .pack = &RSCACHE_SYNTH_BANK_V1, .mixer = &RSCACHE_SYNTH_MIX_V1 }
#define RSCACHE_SOUND_SLOTS_DAT1_V2 { .synth = &RSCACHE_SYNTH_V2, .pack = &RSCACHE_SYNTH_BANK_V1, .mixer = &RSCACHE_SYNTH_MIX_V1 }
#define RSCACHE_SOUND_SLOTS_DAT2 { .synth = &RSCACHE_SYNTH_V2, .pack = &RSCACHE_SYNTH_ARCHIVE_V1, .mixer = &RSCACHE_SYNTH_MIX_V2 }

#define RSCACHE_SOUND_SLOTS_LC225 RSCACHE_SOUND_SLOTS_DAT1_V1
#define RSCACHE_SOUND_SLOTS_LC245_2 RSCACHE_SOUND_SLOTS_DAT1_V1
#define RSCACHE_SOUND_SLOTS_LC254 RSCACHE_SOUND_SLOTS_DAT1_V1
#define RSCACHE_SOUND_SLOTS_LC289 RSCACHE_SOUND_SLOTS_DAT1_V2
#define RSCACHE_SOUND_SLOTS_OSRS184_KRONOS RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS230 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS231 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS232 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS233 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS234 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS235 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS236 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS237 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS238 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS239 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS241 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS242 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_OSRS243 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_RS530 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_RS558 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_RS634 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_RS634_VOID RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_RS643 RSCACHE_SOUND_SLOTS_DAT2
#define RSCACHE_SOUND_SLOTS_RS727 RSCACHE_SOUND_SLOTS_DAT2

#endif

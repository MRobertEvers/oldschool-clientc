#ifndef RSCACHE_REVISIONS_SLOTS_MUSIC_H
#define RSCACHE_REVISIONS_SLOTS_MUSIC_H

/*
 * Per-revision initialisers for `struct RSCache_MusicSlots`
 * (src/forms/music/music_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.music` member.
 *
 * OWNED BY THE MUSIC AREA AGENT. Data only: no `if`, `switch`, `for`, `while`
 * or `?:` (make check-forms).
 *
 * dat1 (lc225, lc245_2, lc254, lc289): no music in the cache at all -- every
 * slot NULL. A datatype a revision lacks is a NULL slot; the caller tests it.
 *
 * dat2: tracks and jingles are both jmid_v1 (one layout, two tables), patches
 * patch_v1, music samples vorbis_shared_v1.
 *
 * MEASURED vs NOT. Of the OldSchool rows, test/test_music.c checks osrs184,
 * osrs230 and osrs239 when those caches are on disk (every patch consumed to
 * the byte, every song's written size equal to its counted size); the other
 * osrs rows are the same lineage and not opened by any test. The RS2 rows
 * (rs530, rs558, rs634, rs634_void, rs643, rs727) are UNMEASURED: nothing
 * verifies that those caches' songs, patches or samples consume exactly under
 * these layouts -- test_music.c does not open them, and its own note says the
 * RS2-era corpus caches predate the Vorbis soundbank, so the sample slot is
 * the least certain of the four. They carry v1 because the shared decoders are
 * what the client uses on them today (it plays rs727 tracks through them).
 * Measure before trusting, and split a form if a cache disagrees.
 */

#include "../../dat2disk.h"
#include "../../forms/music/music_slots.h"

#define RSCACHE_MUSIC_SLOTS_NONE                                                                   \
    {                                                                                              \
        .track = { .form = NULL, .table = 0 }, .jingle = { .form = NULL, .table = 0 },             \
        .patch = NULL, .patch_table = 0, .sample = NULL, .sample_table = 0,                        \
    }

#define RSCACHE_MUSIC_SLOTS_DAT2_V1                                                                \
    {                                                                                              \
        .track = { .form = &RSCACHE_JMID_V1, .table = RSCACHE_DAT2_TABLE_MUSIC_TRACKS },           \
        .jingle = { .form = &RSCACHE_JMID_V1, .table = RSCACHE_DAT2_TABLE_MUSIC_JINGLES },         \
        .patch = &RSCACHE_PATCH_V1, .patch_table = RSCACHE_DAT2_TABLE_MUSIC_PATCHES,               \
        .sample = &RSCACHE_VORBIS_SHARED_V1, .sample_table = RSCACHE_DAT2_TABLE_MUSIC_SAMPLES,     \
    }

/* dat1: no music. */
#define RSCACHE_MUSIC_SLOTS_LC225 RSCACHE_MUSIC_SLOTS_NONE
#define RSCACHE_MUSIC_SLOTS_LC245_2 RSCACHE_MUSIC_SLOTS_NONE
#define RSCACHE_MUSIC_SLOTS_LC254 RSCACHE_MUSIC_SLOTS_NONE
#define RSCACHE_MUSIC_SLOTS_LC289 RSCACHE_MUSIC_SLOTS_NONE
#define RSCACHE_MUSIC_SLOTS_RS377 RSCACHE_MUSIC_SLOTS_NONE

/* OldSchool dat2: measured (see above). */
#define RSCACHE_MUSIC_SLOTS_OSRS1 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS184_KRONOS RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS184 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS230 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS222 RSCACHE_MUSIC_SLOTS_OSRS230
#define RSCACHE_MUSIC_SLOTS_OSRS223 RSCACHE_MUSIC_SLOTS_OSRS230
#define RSCACHE_MUSIC_SLOTS_OSRS224 RSCACHE_MUSIC_SLOTS_OSRS230
#define RSCACHE_MUSIC_SLOTS_OSRS225 RSCACHE_MUSIC_SLOTS_OSRS230
#define RSCACHE_MUSIC_SLOTS_OSRS226 RSCACHE_MUSIC_SLOTS_OSRS230
#define RSCACHE_MUSIC_SLOTS_OSRS227 RSCACHE_MUSIC_SLOTS_OSRS230
#define RSCACHE_MUSIC_SLOTS_OSRS228 RSCACHE_MUSIC_SLOTS_OSRS230
#define RSCACHE_MUSIC_SLOTS_OSRS229 RSCACHE_MUSIC_SLOTS_OSRS230
#define RSCACHE_MUSIC_SLOTS_OSRS231 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS232 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS233 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS234 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS235 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS236 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS237 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS238 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS239 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS240 RSCACHE_MUSIC_SLOTS_OSRS239
#define RSCACHE_MUSIC_SLOTS_OSRS241 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS242 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_OSRS243 RSCACHE_MUSIC_SLOTS_DAT2_V1

/* RS2 dat2: UNMEASURED (see above). */
#define RSCACHE_MUSIC_SLOTS_RS530 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_RS558 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_RS634 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_RS634_VOID RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_RS643 RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_RS643_VOID RSCACHE_MUSIC_SLOTS_DAT2_V1
#define RSCACHE_MUSIC_SLOTS_RS727 RSCACHE_MUSIC_SLOTS_DAT2_V1

#endif

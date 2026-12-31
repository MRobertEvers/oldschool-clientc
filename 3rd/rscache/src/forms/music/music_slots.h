#ifndef RSCACHE_FORMS_MUSIC_SLOTS_H
#define RSCACHE_FORMS_MUSIC_SLOTS_H

/*
 * The music area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * music datatype, the canonical form a revision calls.
 *
 * Covers: music tracks and jingles (songs), patches and music samples.
 *
 * OWNED BY THE MUSIC AREA AGENT. Only that agent edits this file, its
 * src/forms/music/ directory and src/revisions/slots/slots_music.h. See
 * src/forms/README.md.
 *
 * Members are function pointers to forms (or small const descriptors), never
 * flags or version numbers for a codec to branch on. A revision with no form
 * for a member leaves it NULL (the `{ 0 }` initialiser does that): the
 * datatype is not in that revision's cache, and the CALLER tests the slot
 * before it loads anything (dat1 caches have no music at all).
 *
 * There is no whole-cache music loader behind these. The application decides
 * what to load, fetches the archive from the table the slot names, and hands
 * the bytes to the slot's form:
 *
 *     const struct RSCache_SongSlot* slot = &rev->music.jingle;
 *     if( slot->form )
 *         song = slot->form->new_decode(archive->data, archive->data_size);
 */

#include "music_forms.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>

/** A song datatype (tracks or jingles): its layout and its table. */
struct RSCache_SongSlot
{
    /** NULL: the revision's cache carries no such songs. */
    const struct RSCache_SongForm* form;
    /** enum RSCache_Dat2Table role (src/dat2disk.h) the archives live in,
     *  RSCACHE_DAT2_TABLE_MUSIC_TRACKS or _MUSIC_JINGLES. Resolve it to a
     *  table id with RSCache_Dat2DiskTableId. Meaningless when `form` is NULL. */
    int table;
};

struct RSCache_MusicSlots
{
    /** Music tracks (dat2 index 6). */
    struct RSCache_SongSlot track;
    /** Jingles (dat2 index 11): the same layout as tracks, another table. */
    struct RSCache_SongSlot jingle;

    /** Instrument patches (dat2 index 15); NULL when the cache has none. */
    const struct RSCache_PatchForm* patch;
    /** enum RSCache_Dat2Table role of the patches. Meaningless when `patch`
     *  is NULL. */
    int patch_table;

    /** How the music samples the patches play are packaged; NULL when the
     *  cache has none. */
    const struct RSCache_MusicSampleForm* sample;
    /** enum RSCache_Dat2Table role of the music samples. Meaningless when
     *  `sample` is NULL. */
    int sample_table;
};

/* Small questions a caller asks of a revision's music, e.g.
 * `RSCache_MusicSlotsHasJingles(&profile->rev->music)` -- after the caller has
 * checked `rev` itself, which is NULL for a profile with no revision table. */

static inline bool
RSCache_MusicSlotsHasTracks(const struct RSCache_MusicSlots* music)
{
    assert(music);
    return music->track.form != NULL;
}

static inline bool
RSCache_MusicSlotsHasJingles(const struct RSCache_MusicSlots* music)
{
    assert(music);
    return music->jingle.form != NULL;
}

static inline bool
RSCache_MusicSlotsHasPatches(const struct RSCache_MusicSlots* music)
{
    assert(music);
    return music->patch != NULL;
}

static inline bool
RSCache_MusicSlotsHasSamples(const struct RSCache_MusicSlots* music)
{
    assert(music);
    return music->sample != NULL;
}

#endif

#ifndef RSCACHE_FORMS_MUSIC_SLOTS_H
#define RSCACHE_FORMS_MUSIC_SLOTS_H

/*
 * The music area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * music datatype, the canonical form a revision calls.
 *
 * Covers: music songs (midi tracks) and patches.
 *
 * OWNED BY THE MUSIC AREA AGENT. Only that agent edits this file, its
 * src/forms/music/ directory and src/revisions/slots/slots_music.h. See
 * src/forms/README.md.
 *
 * Members are function pointers to forms (or small const descriptors), never
 * flags or version numbers for a codec to branch on. A revision with no form
 * for a member leaves it NULL (the `{ 0 }` initialiser does that).
 */

struct RSCache_MusicSlots
{
    /** Placeholder so the struct is not empty before the first music form
     *  lands. Delete it in the same change that adds the first real member. */
    int _unmigrated;
};

#endif

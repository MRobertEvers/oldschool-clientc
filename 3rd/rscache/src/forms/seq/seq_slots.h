#ifndef RSCACHE_FORMS_SEQ_SLOTS_H
#define RSCACHE_FORMS_SEQ_SLOTS_H

/*
 * The seq area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * seq datatype, the canonical form a revision calls.
 *
 * Covers: sequences (animation configs) and bas.
 *
 * OWNED BY THE SEQ AREA AGENT. Only that agent edits this file, its
 * src/forms/seq/ directory and src/revisions/slots/slots_seq.h. See
 * src/forms/README.md.
 *
 * Members are function pointers to forms (or small const descriptors), never
 * flags or version numbers for a codec to branch on. A revision with no form
 * for a member leaves it NULL (the `{ 0 }` initialiser does that).
 */

struct RSCache_SeqSlots
{
    /** Placeholder so the struct is not empty before the first seq form
     *  lands. Delete it in the same change that adds the first real member. */
    int _unmigrated;
};

#endif

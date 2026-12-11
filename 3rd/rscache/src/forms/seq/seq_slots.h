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
 * A member is typed by the RECORD its form decodes, so a public entry point
 * can never hand a form the wrong struct. Every revision states every member
 * (src/revisions/slots/slots_seq.h), including for records it does not have
 * (a dat1 cache's dat2 sequence, OldSchool bas): those name the form the dat2
 * entry points always decoded such a profile with, so stating them changes no
 * call. A public entry point reaches these through RSCache_ProfileRev: a
 * profile without a table asserts there.
 */

#include "seq_forms.h"

struct RSCache_SeqSlots
{
    /** Sequence records of a dat2 cache: `struct RSCache_Dat2ConfigSequence`
     *  (seq_osrs_v1..v3, seq_rs2_v1..v2). */
    const struct RSCache_OpForm* seq;
    /** Entries of a dat1 "seq.dat": `struct RSCache_Dat1ConfigSeq`
     *  (seq_jag_v1). NULL on dat2 revisions: no dat2 entry point reads
     *  it, and the dat1 entry points take no profile (dat1 has one layout). */
    const struct RSCache_OpForm* seq_jag;
    /** BAS records: `struct RSCache_Dat2ConfigBas` (bas_rs2_v1..v2). */
    const struct RSCache_OpForm* bas;
};

#endif

#ifndef RSCACHE_FORMS_ANIM_SLOTS_H
#define RSCACHE_FORMS_ANIM_SLOTS_H

/*
 * The anim area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * animation datatype, the canonical form a revision calls.
 *
 * Covers: dat2 frames and framemaps (anim_forms.h).
 *
 * Not here, because no revision lays them out differently and no entry point
 * takes a profile: dat2 animaya (dat2_animaya.c, versioned by a byte inside the
 * file), skeletal bases (dat2_skeletalbase.c, a framemap's tail) and dat1
 * animation frames (dat1_anim_frame.c).
 *
 * OWNED BY THE ANIM AREA AGENT. Only that agent edits this file, its
 * src/forms/anim/ directory and src/revisions/slots/slots_anim.h. See
 * src/forms/README.md.
 *
 * Every revision states every member (src/revisions/slots/slots_anim.h), even
 * one whose cache holds no dat2 frames (dat1): that is the form the pre-forms
 * derivation gave it. A profile without a revision table is refused
 * (RSCache_ProfileRev asserts).
 */

#include "anim_forms.h"

struct RSCache_AnimSlots
{
    /** dat2 animation frames (table 0): frame_v1, frame_v2. */
    const struct RSCache_FrameForm* frame;
    /** dat2 framemaps (table 1): framemap_v1, framemap_v3. */
    const struct RSCache_FramemapForm* framemap;
};

#endif

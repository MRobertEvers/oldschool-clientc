#ifndef TORIDRAW_ZONE_CHECK_H
#define TORIDRAW_ZONE_CHECK_H

/*
 * THE REUSE CROSS-CHECK (TORIRS_ZONE_REUSE_CHECK=1; off by default, and
 * nothing here runs or is kept when it is off). Zones are kept across a
 * rebuild by RULES on the build's inputs (toridraw_scene.c, the reuse rule
 * the world builder registers); this is how a run proves the rules right: a
 * zone sent keeps a copy of what each of its adds baked from, and a zone the
 * rules keep is compared, add for add, against what the window to come would
 * have sent in its place. Slow and large on purpose; no hash, nothing on a
 * wire, nothing outside this mode.
 */

#include "toridraw_types.h"

#include <stdbool.h>
#include <stddef.h>

/* One add as it was sent: a private copy of every array and field a zone's
 * bake reads of its model, and its place from the zone's origin. */
struct ToriDraw_ZoneCheckRecord
{
    int element_id;
    struct ToriDraw_Position local;
    int array_count;
    struct
    {
        const char* name;
        void* data;
        size_t bytes;
    } arrays[32];
};

/* Copy what a bake reads of `model` (a full model) and its zone-local place. */
void
ToriDraw_ZoneCheckRecordTake(
    struct ToriDraw_ZoneCheckRecord* out,
    int element_id,
    struct ToriDraw_ModelHandle model,
    const struct ToriDraw_Position* local);

void
ToriDraw_ZoneCheckRecordFree(struct ToriDraw_ZoneCheckRecord* record);

/* Whether `model` at `local` bakes what `kept` did. False: `what` says the
 * first field that differs and where. */
bool
ToriDraw_ZoneCheckRecordSame(
    const struct ToriDraw_ZoneCheckRecord* kept,
    struct ToriDraw_ModelHandle model,
    const struct ToriDraw_Position* local,
    char* what,
    size_t what_size);

#endif

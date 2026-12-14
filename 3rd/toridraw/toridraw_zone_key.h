#ifndef TORIDRAW_ZONE_KEY_H
#define TORIDRAW_ZONE_KEY_H

/* The zones' content keys: toridraw_zone_key.c has why and what is in them. */

#include "toridraw_types.h"

#include <stdint.h>

/* One 64-bit word into a running hash. */
uint64_t
ToriDraw_KeyMix(
    uint64_t h,
    uint64_t v);

/* What a bake reads of a model -- its geometry, lit colours, per-face state
 * and texture inputs -- as a 64-bit hash, never 0. The same for the same
 * content whichever kind holds it (owned, shared, lent faces); a shared
 * model's and a loan's face arrays are hashed once. */
uint64_t
ToriDraw_ModelContentHash(struct ToriDraw_ModelHandle model);

/* The face arrays alone (TORIDRAW_SHARED_FACE_FIELDS, with the counts): what
 * ToriDraw_ModelContentHash folds in for them. */
uint64_t
ToriDraw_ModelFacesHash(const struct ToriDraw_Model* model);

/* A zone's key: Begin, an Element for each of its records in sending order
 * (its model's content hash and its position relative to the zone's origin),
 * End with their count. Never 0. */
uint64_t
ToriDraw_ZoneKeyBegin(void);

uint64_t
ToriDraw_ZoneKeyElement(
    uint64_t key,
    uint64_t content_hash,
    const struct ToriDraw_Position* local);

uint64_t
ToriDraw_ZoneKeyEnd(
    uint64_t key,
    int elements);

#endif

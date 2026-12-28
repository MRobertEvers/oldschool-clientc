#ifndef ZONE_OWNERS_H
#define ZONE_OWNERS_H

/*
 * WHO FREES A ZONE OF THE SCENE.
 *
 * A place of a region is one zone of the caller's scene, and several regions may name the
 * same one: the next window's takes over what is carried (worldstream.h, CARRIED), and the
 * one before is freed over many frames. ONE of them owns it, or none:
 *
 *   the region it was made for, from when that is read;
 *   the stream, from when a version of it is begun (MAKE) until that is freed (FREE), whichever
 *     regions name it meanwhile;
 *   the region it was begun in again, if it is let go before it is made (CANCEL);
 *   another that names it, when its owner goes and no version of it was ever begun.
 *
 * So it is freed once, and by nobody while a picture may show it. The caller says when each
 * of these happens and is told whether a zone is to be freed.
 *
 * Depends on the window of worldstream.h and libc. No allocation, no statics.
 */

#include "worldstream/worldstream.h"

#include <stdbool.h>
#include <stdint.h>

#define ZONE_OWNERS_REGIONS_MAX 16

struct ZoneOwnersRegion
{
    /* The caller's; NULL: none is here. */
    void* region;
    struct WorldStreamWindow window;
    /* By place, the caller's memory: it owns the zone there. */
    uint8_t* owns;
    /* It is being let go: nothing is left to it any more. */
    bool going;
};

struct ZoneOwners
{
    struct ZoneOwnersRegion regions[ZONE_OWNERS_REGIONS_MAX];
    /* The scene's zone at a place of a region, or `none`: it is not read yet. */
    uint32_t (*zone_at)(
        void* region,
        int place);
    uint32_t none;
};

/* `owns`: a byte for each place, zeroed, kept by the caller until Remove. */
void
ZoneOwners_Add(
    struct ZoneOwners* owners,
    void* region,
    struct WorldStreamWindow window,
    uint8_t* owns);

/* It names no zone any more. */
void
ZoneOwners_Remove(
    struct ZoneOwners* owners,
    void* region);

/* The zone at `place` is made for `region`, and nobody has begun a version of it. */
void
ZoneOwners_Own(
    struct ZoneOwners* owners,
    void* region,
    int place);

/* A version of it is begun as `region`'s: it is the stream's. */
void
ZoneOwners_Begin(
    struct ZoneOwners* owners,
    void* region,
    int place);

/* `region` goes. True: the zone at `place` was its, and nobody else names it: it is the
 * caller's to free now. */
bool
ZoneOwners_LetGo(
    struct ZoneOwners* owners,
    void* region,
    int place);

#endif

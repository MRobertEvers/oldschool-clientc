#ifndef TASK_CACHE_PROFILE_H
#define TASK_CACHE_PROFILE_H

/*
 * PROFILE: a cache's profile as it crosses to a worker. `struct RSCache` holds
 * a pointer to a static table of the address space that made it, and a
 * browser's worker has a memory of its own: there the pointer names whatever
 * bytes are at that address. So what crosses is the profile's identity --
 * (game, epoch, revision, quirks), which names one listed table
 * (RSCache_RevForIdentity), and the wide-id set a wide revision adds to it
 * (RSCache_ProfileWiden) -- and the other side binds it to its own table.
 */

#include <rscache.h>

#include <assert.h>
#include <stdint.h>

struct TaskCacheProfile
{
    int32_t game;
    int32_t epoch;
    int32_t revision;
    uint32_t quirks;
    /* RSCACHE_WIDE_* of the profile's table; 0 for a Jagex table. */
    uint32_t wide;
    /* 0: the profile had no table (RSCache_ProfileZero's, an identity no
     * table lists); the bound one has none either. */
    int32_t has_rev;
};

static inline struct TaskCacheProfile
TaskCacheProfile_Of(struct RSCache const* profile)
{
    struct TaskCacheProfile wire;

    assert(profile);
    wire.game = profile->game;
    wire.epoch = profile->epoch;
    wire.revision = profile->revision;
    wire.quirks = profile->quirks;
    wire.has_rev = profile->rev ? 1 : 0;
    wire.wide = profile->rev ? RSCache_ProfileWide(profile) : 0u;
    return wire;
}

/* The profile in THIS address space: the same identity, this module's table. */
static inline struct RSCache
TaskCacheProfile_Bind(struct TaskCacheProfile const* wire)
{
    struct RSCache profile;

    assert(wire);
    profile = RSCache_ProfileZero();
    profile.game = wire->game;
    profile.epoch = wire->epoch;
    profile.revision = wire->revision;
    profile.quirks = wire->quirks;
    if( !wire->has_rev )
        return profile;
    profile.rev = RSCache_RevForIdentity(wire->game, wire->epoch, wire->revision, wire->quirks);
    assert(profile.rev && "the worker links no table for the client's cache revision");
    if( wire->wide != 0u )
    {
        bool const widened = RSCache_ProfileWiden(&profile, wire->wide);

        assert(widened && "the worker links no wide revision for the client's wide-id set");
        (void)widened;
    }
    return profile;
}

#endif

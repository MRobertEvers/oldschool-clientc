#ifndef TASKWORKER_PROFILE_H
#define TASKWORKER_PROFILE_H

/*
 * A cache profile as it crosses to a worker half.
 *
 * `struct RSCache` is not a wire value: since the revision tables
 * (rscache_profile.h, 2026-12-10) it carries `rev`, a pointer to a static
 * table in the address space that made it. A native thread shares that
 * space, so a start that copied the struct whole kept working there. The
 * web's worker is another module instance with its own memory
 * (taskworker_worker_main.c): the copied pointer named whatever bytes sat at
 * that address in the worker, and the first decode through it called a
 * function slot read out of them. Chrome reports "null function", Safari
 * "call_indirect to a signature that does not match", the Web Worker dies,
 * and every pair goes inline for the rest of the session -- the sound
 * renders, the music and sound sample decodes, the world map and the world
 * rebuild all back on the game thread (live world, 2026-12-13: session
 * d77fe08196f59c4e lost its worker 28 s after boot in
 * RSCache_SoundEffectNewDecode under TaskWorker_Threaded_SoundRender_Run,
 * and each level-up jingle then decoded on the game thread in 20..40 ms
 * steps).
 *
 * So a threaded start carries the profile's IDENTITY and the half binds it
 * to its own table. The identity is (game, epoch, revision, quirks), which
 * names one listed table (RSCache_RevForIdentity), plus the wide-id set: a
 * wide revision (osrs243_<set>) shares its base's identity and differs only
 * by that set (RSCache_ProfileWiden).
 *
 * An inline start stays a `struct RSCache`: it never leaves the game thread.
 */

#include <rscache.h>

#include <assert.h>
#include <stdint.h>

struct TaskWorker_WireProfile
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

static inline struct TaskWorker_WireProfile
TaskWorker_WireProfile_Of(struct RSCache const* profile)
{
    struct TaskWorker_WireProfile wire;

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
TaskWorker_WireProfile_Bind(struct TaskWorker_WireProfile const* wire)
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

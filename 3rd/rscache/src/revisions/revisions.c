#include "revisions.h"
#include <assert.h>

#include <string.h>

/*
 * Names to tables, in the spirit of rsprot's ProtRepository: name in, profile
 * out, no allocation and no hashing. Every canonical table name resolves
 * through the registry (rscache_revs[], src/rscache_rev.c); this list holds
 * only the extra spellings the manifests' [net:boot] rev= field and --rev
 * use, so a caller can hand either straight through.
 */

struct revision_alias
{
    const char* name;
    const struct RSCache_Rev* rev;
};

static const struct revision_alias REVISION_ALIASES[] = {
    /* `cache.osrs184` is a Kronos-shaped cache (EXCEPTIONS.md D9) and is
     * opened as "kronos"; "osrs184" is the stock build. */
    { "kronos", &RSCACHE_REV_OSRS184_KRONOS },
    { "530", &RSCACHE_REV_RS530 },
    { "558", &RSCACHE_REV_RS558 },
    { "634", &RSCACHE_REV_RS634 },
    /* Same revision, plus the repack quirk that cache's map locs need. */
    { "void634", &RSCACHE_REV_RS634_VOID },
    { "643", &RSCACHE_REV_RS643 },
    { "727", &RSCACHE_REV_RS727 },
};

#define REVISION_ALIAS_COUNT ((int)(sizeof(REVISION_ALIASES) / sizeof(REVISION_ALIASES[0])))

struct RSCache
RSCache_ProfileFromRev(const struct RSCache_Rev* rev)
{
    assert(rev);

    struct RSCache cache = RSCache_ProfileZero();
    cache.game = rev->game;
    cache.epoch = rev->epoch;
    cache.revision = rev->revision;
    cache.quirks = rev->quirks;
    cache.rev = rev;
    return cache;
}

struct RSCache
RSCache_ProfileDat2Osrs242(void)
{
    return RSCache_ProfileFromRev(&RSCACHE_REV_OSRS242);
}

struct RSCache
RSCache_ProfileDat1Lc254(void)
{
    return RSCache_ProfileFromRev(&RSCACHE_REV_LC254);
}

bool
RSCache_ProfileByName(
    const char* name,
    struct RSCache* out)
{
    assert(name);
    assert(out);

    for( int i = 0; i < rscache_revs_count; i++ )
    {
        if( strcmp(rscache_revs[i]->name, name) == 0 )
        {
            *out = RSCache_ProfileFromRev(rscache_revs[i]);
            return true;
        }
    }
    for( int i = 0; i < REVISION_ALIAS_COUNT; i++ )
    {
        if( strcmp(REVISION_ALIASES[i].name, name) == 0 )
        {
            *out = RSCache_ProfileFromRev(REVISION_ALIASES[i].rev);
            return true;
        }
    }
    return false;
}

struct RSCache
RSCache_ProfileForIdentity(
    int game,
    int epoch,
    int revision,
    uint32_t quirks)
{
    struct RSCache profile = RSCache_ProfileZero();
    profile.game = game;
    profile.epoch = epoch;
    profile.revision = revision;
    profile.quirks = quirks;

    /* The table is matched on all four fields, quirks included: a stock 184
     * must not pick up the Kronos build's forms. NULL when none is listed. */
    profile.rev = RSCache_RevForIdentity(game, epoch, revision, quirks);

    return profile;
}

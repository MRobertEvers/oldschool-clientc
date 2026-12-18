#include "rscache_rev.h"

#include "../include/rscache_revs.h"
#include "revisions/revisions.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

/* The registry. Adding a revision: its table file in src/revisions/tables/,
 * its macro in each src/revisions/slots/slots_<area>.h, its extern in
 * include/rscache_revs.h, a row here and an include in rscache_unity.c
 * (README.md "Adding a revision"). RSCache_ProfileByName then answers its
 * name; an alias goes in src/revisions/revisions.c. */
const struct RSCache_Rev* const rscache_revs[] = {
    &RSCACHE_REV_LC225,
    &RSCACHE_REV_LC245_2,
    &RSCACHE_REV_LC254,
    &RSCACHE_REV_LC289,
    &RSCACHE_REV_RS377,
    &RSCACHE_REV_OSRS1,
    &RSCACHE_REV_OSRS184,
    &RSCACHE_REV_OSRS184_KRONOS,
    &RSCACHE_REV_OSRS222,
    &RSCACHE_REV_OSRS223,
    &RSCACHE_REV_OSRS224,
    &RSCACHE_REV_OSRS225,
    &RSCACHE_REV_OSRS226,
    &RSCACHE_REV_OSRS227,
    &RSCACHE_REV_OSRS228,
    &RSCACHE_REV_OSRS229,
    &RSCACHE_REV_OSRS230,
    &RSCACHE_REV_OSRS231,
    &RSCACHE_REV_OSRS232,
    &RSCACHE_REV_OSRS233,
    &RSCACHE_REV_OSRS234,
    &RSCACHE_REV_OSRS235,
    &RSCACHE_REV_OSRS236,
    &RSCACHE_REV_OSRS237,
    &RSCACHE_REV_OSRS238,
    &RSCACHE_REV_OSRS239,
    &RSCACHE_REV_OSRS240,
    &RSCACHE_REV_OSRS241,
    &RSCACHE_REV_OSRS242,
    &RSCACHE_REV_OSRS243,
    &RSCACHE_REV_RS530,
    &RSCACHE_REV_RS558,
    &RSCACHE_REV_RS634,
    &RSCACHE_REV_RS634_VOID,
    &RSCACHE_REV_RS643,
    &RSCACHE_REV_RS643_VOID,
    &RSCACHE_REV_RS727,
};

const int rscache_revs_count = (int)(sizeof(rscache_revs) / sizeof(rscache_revs[0]));

const struct RSCache_Rev*
RSCache_RevByName(const char* name)
{
    assert(name);

    for( int i = 0; i < rscache_revs_count; i++ )
    {
        if( strcmp(rscache_revs[i]->name, name) == 0 )
            return rscache_revs[i];
    }

    /* The manifest/CLI aliases ("kronos", "643", ...). */
    struct RSCache profile;
    if( RSCache_ProfileByName(name, &profile) )
        return profile.rev;
    return NULL;
}

const struct RSCache_Rev*
RSCache_RevForIdentity(
    int game,
    int epoch,
    int revision,
    uint32_t quirks)
{
    for( int i = 0; i < rscache_revs_count; i++ )
    {
        const struct RSCache_Rev* rev = rscache_revs[i];
        if( rev->game == game && rev->epoch == epoch && rev->revision == revision &&
            rev->quirks == quirks )
            return rev;
    }
    return NULL;
}

const struct RSCache_Rev*
RSCache_RevFor(
    int game,
    int epoch,
    int revision)
{
    return RSCache_RevForIdentity(game, epoch, revision, RSCACHE_QUIRK_NONE);
}

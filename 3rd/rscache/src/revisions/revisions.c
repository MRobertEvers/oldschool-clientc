#include "revisions.h"
#include <assert.h>

#include <string.h>

/*
 * The revision registry.
 *
 * A flat table built once, in the spirit of rsprot's ProtRepository: name in,
 * profile out, no allocation and no hashing. Keeping it in one place means the
 * set of supported revisions is greppable, and adding one is a single row.
 *
 * Names match the vocabulary already used by --rev and by the manifests'
 * [net:boot] rev= field, so a caller can hand either straight through.
 */

struct revision_entry
{
    const char* name;
    struct RSCache (*profile)(void);
};

static const struct revision_entry REVISIONS[] = {
    /* dat1 */
    { "lc225", RSCache_ProfileDat1Lc225 },
    { "lc254", RSCache_ProfileDat1Lc254 },
    { "lc245_2", RSCache_ProfileDat1Lc245_2 },
    { "lc289", RSCache_ProfileDat1Lc289 },
    { "rs377", RSCache_ProfileDat1Rs377 },
    /* dat2 */
    /* Stock 184. `cache.osrs184` is a Kronos-shaped cache (EXCEPTIONS.md D9)
     * and is opened as "kronos". */
    { "osrs184", RSCache_ProfileDat2Osrs184 },
    { "osrs184_kronos", RSCache_ProfileDat2Osrs184Kronos },
    { "kronos", RSCache_ProfileDat2Osrs184Kronos },
    { "osrs230", RSCache_ProfileDat2Osrs230 },
    { "osrs231", RSCache_ProfileDat2Osrs231 },
    { "osrs232", RSCache_ProfileDat2Osrs232 },
    { "osrs233", RSCache_ProfileDat2Osrs233 },
    { "osrs234", RSCache_ProfileDat2Osrs234 },
    { "osrs235", RSCache_ProfileDat2Osrs235 },
    { "osrs236", RSCache_ProfileDat2Osrs236 },
    { "osrs237", RSCache_ProfileDat2Osrs237 },
    { "osrs238", RSCache_ProfileDat2Osrs238 },
    { "osrs239", RSCache_ProfileDat2Osrs239 },
    { "osrs241", RSCache_ProfileDat2Osrs241 },
    { "osrs242", RSCache_ProfileDat2Osrs242 },
    { "osrs243", RSCache_ProfileDat2Osrs243 },
    { "530", RSCache_ProfileDat2Rs530 },
    { "rs530", RSCache_ProfileDat2Rs530 },
    { "558", RSCache_ProfileDat2Rs558 },
    { "rs558", RSCache_ProfileDat2Rs558 },
    { "634", RSCache_ProfileDat2Rs634 },
    { "rs634", RSCache_ProfileDat2Rs634 },
    /* Same revision, plus the repack quirk that cache's map locs need. */
    { "void634", RSCache_ProfileDat2Void634 },
    { "643", RSCache_ProfileDat2Rs643 },
    { "rs643", RSCache_ProfileDat2Rs643 },
    /* cache.void634 as manifest_rs634void.ini states it (revision 643). */
    { "rs643_void", RSCache_ProfileDat2Rs643Void },
    { "727", RSCache_ProfileDat2Rs727 },
    { "rs727", RSCache_ProfileDat2Rs727 },
};

#define REVISION_COUNT ((int)(sizeof(REVISIONS) / sizeof(REVISIONS[0])))

bool
RSCache_ProfileByName(
    const char* name,
    struct RSCache* out)
{
    assert(name);
    assert(out);

    for( int i = 0; i < REVISION_COUNT; i++ )
    {
        if( strcmp(REVISIONS[i].name, name) == 0 )
        {
            *out = REVISIONS[i].profile();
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

    /* Exact (game, epoch, revision) match borrows codec pins only. Identity
     * fields and quirks stay as the caller stated them. */
    if( revision != RSCACHE_REVISION_UNKNOWN )
    {
        for( int i = 0; i < REVISION_COUNT; i++ )
        {
            struct RSCache candidate = REVISIONS[i].profile();
            if( candidate.game == game && candidate.epoch == epoch &&
                candidate.revision == revision )
            {
                for( int t = 0; t < RSCACHE_TYPE_COUNT; t++ )
                    profile.codec[t] = candidate.codec[t];
                break;
            }
        }
    }

    /* The table is matched on all four fields, quirks included: a stock 184
     * must not pick up the Kronos build's forms. NULL when none is listed. */
    profile.rev = RSCache_RevForIdentity(game, epoch, revision, quirks);

    return profile;
}
